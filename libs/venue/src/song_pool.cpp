// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/song_pool.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace dc::venue {

namespace {

/// The place of a song with no tempo, after all the others.
constexpr f64 no_place = 2.0;

/// Gives the place of a tempo in its octave, from 0 to less than 1, or no_place.
f64 place_of(f64 bpm) noexcept {
    if (!std::isfinite(bpm) || bpm <= 0.0) {
        return no_place;
    }
    const f64 octave = std::log2(bpm);
    return octave - std::floor(octave);
}

/// Gives the distance of two places on the circle of the octave.
f64 circle_distance(f64 a, f64 b) noexcept {
    const f64 direct = std::abs(a - b);
    return std::min(direct, 1.0 - direct);
}

}  // namespace

/// Compares the steps on the circle of twelve numbers.
bool WheelKey::mixes_with(const WheelKey& other) const noexcept {
    if (number == 0 || other.number == 0) {
        return false;
    }
    const s32 direct = std::abs(number - other.number);
    const s32 steps = std::min(direct, 12 - direct);
    return minor == other.minor ? steps <= 1 : steps == 0;
}

/// Sorts pairs of a place and an index, so that the sort does not move the texts of the songs.
SongPool::SongPool(std::vector<PoolSong> songs) {
    std::vector<std::pair<f64, usize>> order;
    order.reserve(songs.size());
    for (usize i = 0; i < songs.size(); ++i) {
        order.emplace_back(place_of(songs[i].bpm), i);
    }
    std::sort(order.begin(), order.end());
    songs_.reserve(songs.size());
    by_track_.reserve(songs.size());
    for (const auto& [place, index] : order) {
        PoolSong& song = songs[index];
        if (song.track == 0 || !by_track_.emplace(song.track, songs_.size()).second) {
            continue;
        }
        if (place < no_place) {
            places_.push_back(place);
        }
        songs_.push_back(std::move(song));
    }
}

/// Uses the index of the tracks.
const PoolSong* SongPool::find(s64 track) const noexcept {
    const auto it = by_track_.find(track);
    return it == by_track_.end() ? nullptr : &songs_[it->second];
}

/// Goes up and down from the tempo at the same time, around the ends of the octave.
void SongPool::visit_near(f64 bpm, const std::function<bool(const PoolSong&)>& visit) const {
    const usize count = places_.size();
    if (count > 0) {
        const f64 place = place_of(bpm);
        const auto it = std::lower_bound(places_.begin(), places_.end(), place);
        usize up = static_cast<usize>(it - places_.begin()) % count;
        usize down = (up + count - 1) % count;
        for (usize n = 0; n < count; ++n) {
            const bool take_up = circle_distance(places_[up], place) <= circle_distance(places_[down], place);
            const usize index = take_up ? up : down;
            if (!visit(songs_[index])) {
                return;
            }
            if (take_up) {
                up = (up + 1) % count;
            } else {
                down = (down + count - 1) % count;
            }
        }
    }
    for (usize i = count; i < songs_.size(); ++i) {
        if (!visit(songs_[i])) {
            return;
        }
    }
}

/// Goes one time around all the songs.
void SongPool::visit_from(usize first, const std::function<bool(const PoolSong&)>& visit) const {
    for (usize n = 0; n < songs_.size(); ++n) {
        if (!visit(songs_[(first + n) % songs_.size()])) {
            return;
        }
    }
}

/// A tempo that is not known is as far away as possible.
f64 SongPool::tempo_distance(f64 first_bpm, f64 second_bpm) noexcept {
    const f64 a = place_of(first_bpm);
    const f64 b = place_of(second_bpm);
    return a == no_place || b == no_place ? 0.5 : circle_distance(a, b);
}

}  // namespace dc::venue
