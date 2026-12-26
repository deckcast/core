// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/song_source.hpp>

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <array>

namespace dc::venue {

namespace {

/// The source selects one of this number of songs at random, so that two nights are not the same.
constexpr usize max_choices = 16;

/// How far from the tempo a song with a good key can be, in octaves. This is about 4 percent of the tempo, which a
/// player can correct without a sound that is not natural.
constexpr f64 max_key_distance = 0.06;

/// The number of songs in which the source looks for a good key. It keeps the time short in a large pool with no keys.
constexpr usize max_key_search = 4000;

/// The songs from which the source selects one.
struct Choices {
    std::array<const PoolSong*, max_choices> songs{};  ///< The songs.
    usize count{0};                                    ///< The number of songs.

    /// Tells if there is no more space.
    [[nodiscard]] bool full() const noexcept { return count == max_choices; }

    /// Adds a song when there is space.
    void add(const PoolSong& song) noexcept {
        if (!full()) {
            songs[count++] = &song;
        }
    }
};

/// The largest time of a limit in the settings: one week.
constexpr s64 week_ms = 7 * 86'400'000LL;

/// Gives a settings key below a prefix.
std::string key(std::string_view prefix, std::string_view name) {
    std::string text(prefix);
    text.append(".").append(name);
    return text;
}

}  // namespace

/// A value outside the range gives the default.
void SongLimits::bind(SettingsMap& map, std::string_view prefix) {
    map.bind(key(prefix, "no_repeat_ms"), no_repeat_ms, {0, week_ms})
        .bind(key(prefix, "longest_ms"), longest_ms, {0, week_ms})
        .bind(key(prefix, "artist_apart"), artist_apart)
        .bind(key(prefix, "near_tempo"), near_tempo);
}

/// Keeps only the last start of each track.
void PlayLog::add(s64 track, std::string_view artist, s64 at_ms) {
    if (track != 0) {
        last_play_[track] = at_ms;
    }
    last_artist_ = artist;
}

/// Finds the track.
std::optional<s64> PlayLog::last_play(s64 track) const noexcept {
    const auto it = last_play_.find(track);
    return it == last_play_.end() ? std::nullopt : std::optional<s64>(it->second);
}

/// Keeps the references.
SongSource::SongSource(const SongPool& pool, PlayLog& log, SongLimits limits, u32 seed)
    : pool_(pool), log_(log), limits_(limits), random_(seed) {}

/// The subclass decides.
std::optional<PoolSong> SongSource::next(const MixTarget& target, s64 now_ms) {
    return do_next(target, now_ms);
}

/// Writes the log, so that all the sources with this log know the song.
void SongSource::started(const PoolSong& song, s64 now_ms) {
    log_.add(song.track, song.artist, now_ms);
    do_remove(song.track);
}

/// Keeps the broken songs apart from the blocked ones, because set_blocked() replaces those.
void SongSource::failed(const PoolSong& song) {
    broken_.insert(song.track);
    do_remove(song.track);
}

/// Replaces the full set.
void SongSource::set_blocked(std::span<const s64> tracks) {
    blocked_ = {tracks.begin(), tracks.end()};
}

/// Tests the reasons that do not change with the time first.
SongSource::Refusal SongSource::refusal(const PoolSong& song, s64 now_ms) const noexcept {
    if (blocked_.contains(song.track) || broken_.contains(song.track)) {
        return Refusal::blocked;
    }
    if (limits_.longest_ms > 0 && song.length_ms > limits_.longest_ms) {
        return Refusal::too_long;
    }
    const auto last = log_.last_play(song.track);
    return last && now_ms - *last < limits_.no_repeat_ms ? Refusal::played_recently : Refusal::none;
}

/// A song with no artist repeats no artist.
bool SongSource::repeats_artist(const PoolSong& song) const noexcept {
    return limits_.artist_apart && !song.artist.empty() && text::same_name_ascii(song.artist, log_.last_artist());
}

/// Uses an old song when no song is left.
std::optional<PoolSong> SongSource::do_next(const MixTarget& target, s64 now_ms) {
    auto song = choose(target, now_ms);
    return song ? song : oldest();
}

/// Collects the first songs that can play, in the order of the tempo or from a random place. Songs that also mix by key
/// are better, so it looks for them a little further from the tempo.
std::optional<PoolSong> SongSource::choose(const MixTarget& target, s64 now_ms) {
    if (pool_.songs().empty()) {
        return std::nullopt;
    }
    Choices any;
    Choices same_key;
    const PoolSong* same_artist = nullptr;
    const bool near = limits_.near_tempo && target.bpm > 0.0;
    const bool use_key = near && target.key.number != 0;
    usize seen = 0;
    const auto visit = [&](const PoolSong& song) {
        ++seen;
        const bool look_for_key =
            use_key && seen <= max_key_search && SongPool::tempo_distance(song.bpm, target.bpm) <= max_key_distance;
        if (refusal(song, now_ms) == Refusal::none) {
            if (repeats_artist(song)) {
                same_artist = same_artist == nullptr ? &song : same_artist;
            } else {
                any.add(song);
                if (look_for_key && song.key.mixes_with(target.key)) {
                    same_key.add(song);
                }
            }
        }
        return !any.full() || (look_for_key && !same_key.full());
    };
    if (near) {
        pool_.visit_near(target.bpm, visit);
    } else {
        pool_.visit_from(random_() % pool_.songs().size(), visit);
    }
    const Choices& best = same_key.count > 0 ? same_key : any;
    if (best.count > 0) {
        return *best.songs[random_() % best.count];
    }
    // The same artist again is better than a song again.
    return same_artist == nullptr ? std::nullopt : std::optional<PoolSong>(*same_artist);
}

/// Reads all the songs, because this happens only when a small pool is used up.
std::optional<PoolSong> SongSource::oldest() const {
    const PoolSong* result = nullptr;
    s64 result_ms = 0;
    for (const PoolSong& song : pool_.songs()) {
        const auto last = log_.last_play(song.track);
        // At the end of its repeat time, only a reason that does not change with the time can refuse a song.
        if (!last || refusal(song, *last + limits_.no_repeat_ms) != Refusal::none) {
            continue;
        }
        if (result == nullptr || *last < result_ms) {
            result = &song;
            result_ms = *last;
        }
    }
    return result == nullptr ? std::nullopt : std::optional<PoolSong>(*result);
}

/// A value outside the range gives the default.
void GuestLimits::bind(SettingsMap& map, std::string_view prefix) {
    map.bind(key(prefix, "songs"), songs, {1, 1000})
        .bind(key(prefix, "window_ms"), window_ms, {0, week_ms})
        .bind(key(prefix, "fill"), fill);
}

/// Keeps the reference to the pool, because a guest can select only its songs.
GuestSource::GuestSource(const SongPool& pool, PlayLog& log, SongLimits limits, GuestLimits guest, u32 seed)
    : SongSource(pool, log, limits, seed), songs_(pool), guest_limits_(guest) {}

/// Tests the song before the guest, so that the guest first learns that a different song is necessary.
PickAnswer GuestSource::pick(std::string_view guest, s64 track, s64 now_ms) {
    const PoolSong* song = songs_.find(track);
    if (song == nullptr) {
        return PickAnswer::not_in_pool;
    }
    if (std::any_of(waiting_.begin(), waiting_.end(), [&](const GuestPick& p) { return p.song.track == track; })) {
        return PickAnswer::in_list;
    }
    switch (refusal(*song, now_ms)) {
        case Refusal::none: break;
        case Refusal::blocked: return PickAnswer::not_now;
        case Refusal::too_long: return PickAnswer::too_long;
        case Refusal::played_recently: return PickAnswer::played_recently;
    }
    if (picks_left(guest, now_ms) == 0) {
        return PickAnswer::too_many;
    }
    std::erase_if(counts_, [&](const Count& c) { return now_ms - c.at_ms >= guest_limits_.window_ms; });
    counts_.push_back({std::string(guest), now_ms});
    waiting_.push_back({std::string(guest), *song, now_ms});
    return PickAnswer::accepted;
}

/// Counts the songs that are not too old.
s64 GuestSource::picks_left(std::string_view guest, s64 now_ms) const noexcept {
    const auto used = std::count_if(counts_.begin(), counts_.end(), [&](const Count& c) {
        return c.guest == guest && now_ms - c.at_ms < guest_limits_.window_ms;
    });
    return std::max<s64>(guest_limits_.songs - static_cast<s64>(used), 0);
}

/// Keeps the count of the guest, so that a guest cannot add and remove songs without end.
bool GuestSource::remove(s64 track) {
    return std::erase_if(waiting_, [&](const GuestPick& p) { return p.song.track == track; }) != 0;
}

/// A song that can no longer play, for example because a singer selected it, stays in the list until it can.
std::optional<PoolSong> GuestSource::do_next(const MixTarget& target, s64 now_ms) {
    const GuestPick* same_artist = nullptr;
    for (const GuestPick& p : waiting_) {
        if (refusal(p.song, now_ms) != Refusal::none) {
            continue;
        }
        if (!repeats_artist(p.song)) {
            return p.song;
        }
        same_artist = same_artist == nullptr ? &p : same_artist;
    }
    if (same_artist != nullptr) {
        return same_artist->song;
    }
    return guest_limits_.fill ? SongSource::do_next(target, now_ms) : std::nullopt;
}

}  // namespace dc::venue
