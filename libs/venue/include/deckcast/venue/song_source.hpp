// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The choice of the next song when no person mixes: filler music between the singers, and guest mode, in which the
/// guests select the songs. The two use the same limits and the same record of the songs of the night.
///
/// All times are in milliseconds since 1970-01-01 00:00 UTC. The rules do not read a clock.

#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/song_pool.hpp>

#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dc::venue {

/// The limits of a source.
struct SongLimits {
    s64 no_repeat_ms{12 * 3'600'000};  ///< A song does not play again in this time. 12 hours is one night.
    s64 longest_ms{0};                 ///< The longest song, or 0 for no limit. A song with no length is accepted.
    bool artist_apart{true};           ///< The same artist does not play two times in sequence.
    bool near_tempo{true};             ///< Select songs that mix with the song before: the tempo first, then the key.

    /// Connects the limits to the settings of a program. The prefix is, for example, "filler".
    void bind(SettingsMap& map, std::string_view prefix);
};

/// The songs that played tonight. After a restart, the program fills it from its play history.
class PlayLog {
public:
    /// Records the start of a song. Call it in the order of the times.
    void add(s64 track, std::string_view artist, s64 at_ms);

    /// Gives the last start of a track, or nothing.
    [[nodiscard]] std::optional<s64> last_play(s64 track) const noexcept;

    /// Gives the artist of the last song, or an empty text.
    [[nodiscard]] const std::string& last_artist() const noexcept { return last_artist_; }

private:
    std::unordered_map<s64, s64> last_play_;
    std::string last_artist_;
};

/// The song to which the next song must be near.
struct MixTarget {
    f64 bpm{0.0};  ///< The tempo, or 0 for no tempo in particular.
    WheelKey key;  ///< The key.
};

/// Selects songs from a pool on its own. It is the source of filler music, and the base of the other sources. The pool
/// and the log must live longer than this object. Use it from one thread.
class SongSource {
public:
    /// Why a source does not play a song.
    enum class Refusal : u8 {
        none,             ///< The song can play.
        blocked,          ///< A singer has the song in the list, or its file does not open.
        too_long,         ///< The song is longer than SongLimits::longest_ms.
        played_recently,  ///< The song played less than SongLimits::no_repeat_ms ago.
    };

    /// Takes the pool, the log of the night, the limits, and the start of the random numbers.
    SongSource(const SongPool& pool, PlayLog& log, SongLimits limits, u32 seed);

    SongSource(const SongSource&) = delete;
    SongSource& operator=(const SongSource&) = delete;

    /// Destroys the object of the subclass.
    virtual ~SongSource() = default;

    /// Gives the song that must play next, or nothing. The source changes only when started() or failed() follows. When
    /// all the songs played recently, it gives the one that played the longest time ago, so that the room is not
    /// silent.
    [[nodiscard]] std::optional<PoolSong> next(const MixTarget& target, s64 now_ms);

    /// Records that a song of next() started.
    void started(const PoolSong& song, s64 now_ms);

    /// Records that the file of a song does not open. The source does not give it again.
    void failed(const PoolSong& song);

    /// Replaces the tracks that must not play, for example the songs that the singers have in the list tonight.
    void set_blocked(std::span<const s64> tracks);

    /// Tells why a song cannot play now.
    [[nodiscard]] Refusal refusal(const PoolSong& song, s64 now_ms) const noexcept;

    /// Gives the limits.
    [[nodiscard]] const SongLimits& limits() const noexcept { return limits_; }

    /// Changes the limits.
    void set_limits(const SongLimits& limits) noexcept { limits_ = limits; }

protected:
    /// Gives the next song. The base selects from the pool.
    [[nodiscard]] virtual std::optional<PoolSong> do_next(const MixTarget& target, s64 now_ms);

    /// Removes a song that started, or that does not open, from the state of the subclass.
    virtual void do_remove(s64 /*track*/) {}

    /// Tells if a song has the artist of the last song, and the limits do not permit that.
    [[nodiscard]] bool repeats_artist(const PoolSong& song) const noexcept;

private:
    /// Gives one of the songs that can play and are nearest to the target, or nothing.
    [[nodiscard]] std::optional<PoolSong> choose(const MixTarget& target, s64 now_ms);

    /// Gives the song that played the longest time ago, or nothing.
    [[nodiscard]] std::optional<PoolSong> oldest() const;

    const SongPool& pool_;
    PlayLog& log_;
    SongLimits limits_;
    std::unordered_set<s64> blocked_;
    std::unordered_set<s64> broken_;
    std::mt19937 random_;
};

/// The limits of one guest.
struct GuestLimits {
    s64 songs{3};              ///< The number of songs that one guest can select in the time below.
    s64 window_ms{1'800'000};  ///< The time.
    bool fill{true};           ///< When nobody selects a song, the source selects one from the pool.

    /// Connects the limits to the settings of a program. The prefix is, for example, "guest_mode".
    void bind(SettingsMap& map, std::string_view prefix);
};

/// A song that a guest selected.
struct GuestPick {
    std::string guest;  ///< The name that the program gives to a guest, for example the ID of a phone.
    PoolSong song;      ///< The song.
    s64 at_ms{0};       ///< When the guest selected it.
};

/// The answer to a guest.
enum class PickAnswer : u8 {
    accepted,         ///< The song is in the list.
    not_in_pool,      ///< The song is not in the list of songs for guests.
    too_many,         ///< The guest must wait before the next song.
    in_list,          ///< The song is in the list already.
    not_now,          ///< The song cannot play tonight.
    too_long,         ///< The song is too long.
    played_recently,  ///< The song played a short time ago.
};

/// The list of guest mode: it plays the songs of the guests in the order in which they came, and then songs from the
/// pool.
class GuestSource final : public SongSource {
public:
    /// Takes the pool, the log of the night, the limits, and the start of the random numbers.
    GuestSource(const SongPool& pool, PlayLog& log, SongLimits limits, GuestLimits guest, u32 seed);

    /// Adds a song of a guest to the list, when the limits permit it.
    [[nodiscard]] PickAnswer pick(std::string_view guest, s64 track, s64 now_ms);

    /// Gives how many songs a guest can select now.
    [[nodiscard]] s64 picks_left(std::string_view guest, s64 now_ms) const noexcept;

    /// Removes a song from the list. The song still counts for the guest. Gives false when it is not in the list.
    bool remove(s64 track);

    /// Gives the songs that wait, in the order in which the guests selected them.
    [[nodiscard]] const std::vector<GuestPick>& waiting() const noexcept { return waiting_; }

protected:
    /// Gives the first song that can play. A song with the artist of the last song waits for a different one.
    [[nodiscard]] std::optional<PoolSong> do_next(const MixTarget& target, s64 now_ms) override;

    /// Removes the song from the list.
    void do_remove(s64 track) override { remove(track); }

private:
    /// A song that counts for a guest.
    struct Count {
        std::string guest;  ///< The guest.
        s64 at_ms;          ///< The time.
    };

    const SongPool& songs_;
    GuestLimits guest_limits_;
    std::vector<GuestPick> waiting_;
    std::vector<Count> counts_;  ///< The songs of the last GuestLimits::window_ms, in the order of their times.
};

}  // namespace dc::venue
