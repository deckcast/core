// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Plays the songs of the singers: the steps between the list in the database and the player of the program.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/singer_store.hpp>
#include <deckcast/venue/venue_player.hpp>

#include <optional>

namespace dc::venue {

/// Plays one song of a singer at a time. Floor and Vox use the same steps, each with its own player. The store and the
/// player must live longer than this object.
class SingerPlayer {
public:
    /// Takes the list and the player of the program.
    SingerPlayer(SingerStore& store, VenuePlayer& player) noexcept : store_(store), player_(player) {}

    /// Loads a song, takes it in the list, and starts it. When a step fails, the list and the player are as before, and
    /// the player is empty. Thus two programs cannot play a song of the list at the same time.
    [[nodiscard]] Result<void> start(NightId night, SongId song, s64 now_ms);

    /// Call this function regularly, for example 10 times each second. When the song ended, it tells the list and gives
    /// the song one time. The program then records the play in its own play history.
    [[nodiscard]] Result<std::optional<SingerSong>> update(s64 now_ms);

    /// Stops the song and tells the list that it is finished, as when it ends. Gives the song for the play history.
    [[nodiscard]] Result<SingerSong> finish(s64 fade_ms, s64 now_ms);

    /// Stops the song and puts it back in the list.
    [[nodiscard]] Result<void> put_back(s64 fade_ms = 0);

    /// Gives the song that this object plays, or nothing.
    [[nodiscard]] const std::optional<SingerSong>& song() const noexcept { return song_; }

private:
    /// Tells the list that the song ended, and forgets it.
    [[nodiscard]] Result<SingerSong> close(s64 now_ms);

    SingerStore& store_;
    VenuePlayer& player_;
    std::optional<SingerSong> song_;
};

}  // namespace dc::venue
