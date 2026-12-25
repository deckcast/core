// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Plays the songs of a source one after the other, and the rules that tell when filler music and guest mode run.

#include <deckcast/base/result.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/night.hpp>
#include <deckcast/venue/singers.hpp>
#include <deckcast/venue/song_source.hpp>
#include <deckcast/venue/venue_player.hpp>

#include <array>
#include <optional>
#include <string_view>

namespace dc::venue {

/// Plays songs without a stop on two players of a program. When a song is near its end, the next one starts on the
/// other player while the first one fades. The program can match the beats in VenuePlayer::do_play(). The source and
/// the players must live longer than this object. Use it from one thread, not from the audio thread.
class MixPlayer {
public:
    /// Takes the source, the two players, and the length of the fade between two songs.
    MixPlayer(SongSource& source, VenuePlayer& first, VenuePlayer& second, s64 fade_ms = 4000) noexcept
        : source_(source), players_{&first, &second}, fade_ms_(fade_ms) {}

    /// Starts the first song. Give the tempo of the next singer or of the last song, when it is known. Gives the song
    /// for the play history. Gives ErrorCode::conflict when a song plays, and ErrorCode::not_found when the source has
    /// no song that opens.
    [[nodiscard]] Result<PoolSong> start(const MixTarget& target, s64 now_ms);

    /// Call this function regularly, for example 10 times each second. Near the end of a song it starts the next one,
    /// and gives it for the play history. An error stops the mix.
    [[nodiscard]] Result<std::optional<PoolSong>> update(s64 now_ms);

    /// Changes to the next song now.
    [[nodiscard]] Result<PoolSong> skip(s64 now_ms);

    /// Fades the music and stops the mix.
    void stop(s64 fade_ms);

    /// Gives the song that plays, or nothing.
    [[nodiscard]] const std::optional<PoolSong>& song() const noexcept { return song_; }

private:
    /// Starts the next song on the player that is free, and fades the other one.
    [[nodiscard]] Result<PoolSong> change(const MixTarget& target, s64 now_ms);

    SongSource& source_;
    std::array<VenuePlayer*, 2> players_;
    s64 fade_ms_;
    usize active_{0};  ///< The player of song_.
    std::optional<PoolSong> song_;
};

/// When filler music plays between the singers.
struct FillerSettings {
    bool between_singers{true};       ///< Play while the next singer comes to the stage.
    bool when_nobody_waits{true};     ///< Play when no singer is in the list.
    s64 after_song_ms{2000};          ///< The time between the end of a singer and the start of the filler.
    s64 tell_host_after_ms{300'000};  ///< Tell the host when no singer is in the list for this time. 0 is never.

    /// Connects the settings to the settings of a program. The prefix is, for example, "filler".
    void bind(SettingsMap& map, std::string_view prefix);
};

/// What a program must do with the filler now.
struct FillerState {
    bool play{false};       ///< Filler music must play.
    bool nobody{false};     ///< No singer waits. Play full songs, and ask the guests to sing.
    bool tell_host{false};  ///< Tell the host that no singer waits.
};

/// Gives the state of the filler. The time since_ms is the start of the karaoke block, for the time before the first
/// singer.
[[nodiscard]] FillerState filler_state(const SingerList& list, const FillerSettings& settings, s64 since_ms,
                                       s64 now_ms);

/// Tells if the guests select the songs of a program now: the block that has the room is a jukebox block of this
/// program or of no program. Thus guest mode starts and stops with the plan of the night.
[[nodiscard]] bool guests_select(const NightPlan& plan, std::string_view app, s64 now_ms) noexcept;

}  // namespace dc::venue
