// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The singers of each night in the shared database of the venue. Floor and Vox open the same database, so they show
/// the same list.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/singers.hpp>
#include <deckcast/venue/venue_store.hpp>

#include <functional>
#include <string_view>

namespace dc::venue {

/// The singers, their songs and their turns in one database.
///
/// Each change records one change of the entity "singers" with the ID of the night. A program that reads such a change
/// calls list() again. For one thread at a time.
class SingerStore : public OpenVenueStore<SingerStore> {
public:
    /// Gives the singers of a night with their songs and the settings of the turns, from one snapshot of the database.
    [[nodiscard]] Result<SingerList> list(NightId night);

    /// Changes the settings of the turns. TurnSettings::next must be 0 or a singer of the night.
    [[nodiscard]] Result<void> set_turns(NightId night, const TurnSettings& settings);

    // Singers

    /// Adds a singer to singer.night and gives the ID. The new singer is before a different singer, or at the end when
    /// before is 0. The turn does not change: a singer who is new before the next singer sings at the end of the round.
    [[nodiscard]] Result<SingerId> add_singer(const Singer& singer, SingerId before = 0);

    /// Changes the name, the note and the hold of a singer.
    [[nodiscard]] Result<void> update_singer(const Singer& singer);

    /// Moves a singer before a different singer, or to the end when before is 0.
    [[nodiscard]] Result<void> move_singer(NightId night, SingerId singer, SingerId before = 0);

    /// Removes a singer and the songs of the singer. Gives ErrorCode::conflict while one of the songs plays.
    [[nodiscard]] Result<void> remove_singer(NightId night, SingerId singer);

    // Songs

    /// Adds a song at the end of the songs of song.singer and gives the ID. The function uses the singer, the track,
    /// the title, the artist, the key, the length and queued_ms.
    [[nodiscard]] Result<SongId> add_song(const SingerSong& song);

    /// Changes the track, the title, the artist, the key and the length of a song.
    [[nodiscard]] Result<void> update_song(const SingerSong& song);

    /// Moves a song before a different song of the same singer, or to the end when before is 0.
    [[nodiscard]] Result<void> move_song(NightId night, SongId song, SongId before = 0);

    /// Removes a song. Gives ErrorCode::conflict while it plays.
    [[nodiscard]] Result<void> remove_song(NightId night, SongId song);

    // Turns

    /// Skips the next turn. The song must be the song of the next turn: when a different program was first, it is not,
    /// and the function gives ErrorCode::conflict. Thus two hosts that skip at the same time skip one singer only.
    [[nodiscard]] Result<void> skip_turn(NightId night, SongId song, s64 now_ms);

    /// Takes a song that waits, for a program that is ready to play it. The app is the name of the program, for example
    /// "floor". Gives ErrorCode::conflict when the song does not wait, or when a different song plays.
    ///
    /// When it is the turn of the singer, the turn goes to the next singer. When the host takes a different singer
    /// first, the singer whose turn it is does not lose it.
    [[nodiscard]] Result<void> start_song(NightId night, SongId song, std::string_view app, s64 now_ms);

    /// Tells that the song ended, and adds one to the songs of the singer. Gives ErrorCode::conflict when it does not
    /// play in this program.
    ///
    /// The program also records the play in its own play history. The store does not do this, so that a song counts
    /// only in the program that played it.
    [[nodiscard]] Result<void> finish_song(NightId night, SongId song, std::string_view app, s64 now_ms);

    /// Puts a song that plays back in the list. A singer who sang in turn gets the turn back. Use it when the song
    /// stopped too early. Each program can do this, also when the program that played the song stopped working.
    [[nodiscard]] Result<void> put_back(NightId night, SongId song);

private:
    friend class OpenVenueStore<SingerStore>;

    /// Takes the open connection and its change log. Use open().
    explicit SingerStore(Opened opened);

    /// Locks the night, reads its list, runs the change and records it, in one transaction. An error of the change
    /// rolls all back.
    [[nodiscard]] Result<void> edit(NightId night, const std::function<Result<void>(const SingerList&)>& change);

    /// Writes the settings of the turns, and adds the row when the night has none. The night must be locked.
    [[nodiscard]] Result<void> write_turns(NightId night, const TurnSettings& settings);

    /// Writes the settings again with a new next singer, when it is different. The night must be locked.
    [[nodiscard]] Result<void> write_next(const SingerList& list, SingerId next);
};

}  // namespace dc::venue
