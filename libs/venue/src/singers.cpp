// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/singers.hpp>

#include <algorithm>
#include <tuple>
#include <unordered_map>

namespace dc::venue {

namespace {

/// Finds the row with an ID, or gives nullptr.
template <class Row>
const Row* find_row(const std::vector<Row>& rows, s64 id) noexcept {
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const Row& row) { return row.id == id; });
    return it != rows.end() ? &*it : nullptr;
}

/// Each singer in turn, one song each.
class Rotation : public TurnRule {
protected:
    /// Takes the first song of each queue, then the second one, and so on.
    Queue arrange(const std::vector<Queue>& queues) const override {
        Queue order;
        usize rounds = 0;
        for (const Queue& queue : queues) {
            rounds = std::max(rounds, queue.size());
        }
        for (usize round = 0; round < rounds; ++round) {
            for (const Queue& queue : queues) {
                if (round < queue.size()) {
                    order.push_back(queue[round]);
                }
            }
        }
        return order;
    }
};

/// The songs in the order in which the singers asked.
class Arrival final : public TurnRule {
public:
    /// Moves the song behind all the others. The next singer has no effect in this rule.
    Skip skip(const SingerList& list, const SingerSong& /*song*/, s64 now_ms) const override {
        s64 last = now_ms;
        for (const SingerSong& other : list.songs) {
            if (other.state == SongState::waiting) {
                last = std::max(last, other.queued_ms + 1);
            }
        }
        return {list.settings.next, last};
    }

protected:
    /// Sorts by the time of the request, then by the ID.
    Queue arrange(const std::vector<Queue>& queues) const override {
        Queue order;
        for (const Queue& queue : queues) {
            order.insert(order.end(), queue.begin(), queue.end());
        }
        std::sort(order.begin(), order.end(), [](const SingerSong* a, const SingerSong* b) {
            return std::tie(a->queued_ms, a->id) < std::tie(b->queued_ms, b->id);
        });
        return order;
    }
};

/// The rotation, with DJ tracks before each singer.
class BetweenTracks final : public Rotation {
protected:
    /// Adds the length of the DJ tracks.
    s64 gap_ms(const TurnSettings& settings) const noexcept override {
        return settings.change_ms + settings.tracks_between * settings.track_ms;
    }
};

}  // namespace

/// Looks in the list of singers.
const Singer* SingerList::singer(SingerId id) const noexcept {
    return find_row(singers, id);
}

/// Looks in the list of songs.
const SingerSong* SingerList::song(SongId id) const noexcept {
    return find_row(songs, id);
}

/// The store permits one song that plays for each night.
const SingerSong* SingerList::playing() const noexcept {
    const auto it =
        std::find_if(songs.begin(), songs.end(), [](const SingerSong& s) { return s.state == SongState::playing; });
    return it != songs.end() ? &*it : nullptr;
}

/// An ID that is not in the list gives the first singer.
SingerId SingerList::singer_after(SingerId id) const noexcept {
    if (singers.empty() || (singers.size() == 1 && singers.front().id == id)) {
        return 0;
    }
    const Singer* found = singer(id);
    const bool at_end = found == nullptr || found == &singers.back();
    return at_end ? singers.front().id : (found + 1)->id;
}

/// The rules have no data, so one object of each is sufficient.
const TurnRule& TurnRule::of(TurnKind kind) noexcept {
    static const Rotation rotation;
    static const Arrival arrival;
    static const BetweenTracks between_tracks;
    switch (kind) {
        case TurnKind::rotation: break;
        case TurnKind::arrival: return arrival;
        case TurnKind::between_tracks: return between_tracks;
    }
    return rotation;
}

/// Gives the turn to the next singer in the list.
TurnRule::Skip TurnRule::skip(const SingerList& list, const SingerSong& song, s64 /*now_ms*/) const {
    return {list.singer_after(song.singer), std::nullopt};
}

/// Makes one queue for each singer, lets the rule put the songs in order, then adds the times.
std::vector<Turn> TurnRule::turns(const SingerList& list, s64 now_ms) const {
    // Start at the next singer. When this singer is not in the list any more, start at the first one.
    const usize count = list.singers.size();
    const Singer* next = list.singer(list.settings.next);
    const usize first = next != nullptr ? static_cast<usize>(next - list.singers.data()) : 0;
    std::vector<Queue> queues(count);
    std::unordered_map<SingerId, usize> slots;
    slots.reserve(count);
    for (usize i = 0; i < count; ++i) {
        const Singer& singer = list.singers[(first + i) % count];
        if (!singer.held) {
            slots.emplace(singer.id, i);
        }
    }

    // The first turn comes after the song that plays, or after the last song that ended.
    const s64 gap = gap_ms(list.settings);
    const auto length = [&](const SingerSong& s) { return s.length_ms > 0 ? s.length_ms : list.settings.track_ms; };
    s64 start = now_ms;
    for (const SingerSong& song : list.songs) {
        if (song.state == SongState::waiting) {
            if (const auto slot = slots.find(song.singer); slot != slots.end()) {
                queues[slot->second].push_back(&song);
            }
        } else {
            const bool plays = song.state == SongState::playing;
            const s64 end = plays ? std::max(now_ms, song.started_ms + length(song)) : song.ended_ms;
            start = std::max(start, end + gap);
        }
    }
    std::erase_if(queues, [](const Queue& queue) { return queue.empty(); });

    std::vector<Turn> turns;
    for (const SingerSong* song : arrange(queues)) {
        const bool in_time = list.settings.stop_ms == 0 || start < list.settings.stop_ms;
        turns.push_back({song, list.singer(song->singer), start, in_time});
        start += length(*song) + gap;
    }
    return turns;
}

}  // namespace dc::venue
