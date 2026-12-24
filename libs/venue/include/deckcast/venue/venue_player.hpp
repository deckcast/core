// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link from the venue kit to the sound of a program. The kit decides what plays and when. Floor plays it on a
/// deck, and Vox plays it in its main player.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace dc::venue {

/// What a player must play: a full song, or a part of it, for example a clip in a quiz.
struct PlayItem {
    s64 track{0};        ///< The track in the library, or 0 for a song that is not in the library.
    std::string title;   ///< The title.
    std::string artist;  ///< The artist.
    s64 key_shift{0};    ///< The change of the key in semitones.
    s64 from_ms{0};      ///< Where the part starts in the song.
    s64 to_ms{0};        ///< Where the part ends in the song, or 0 for the end of the song.
};

/// The state of a player.
enum class PlayerState : u8 {
    empty,    ///< It has no song.
    ready,    ///< It has a song that did not start.
    playing,  ///< The song plays.
    ended,    ///< The song played to its end.
};

/// Where a player is. The lyrics and the screens follow it.
struct PlayPosition {
    PlayerState state{PlayerState::empty};  ///< The state.
    s64 position_ms{0};                     ///< The position in the song, from the start of the song.
    s64 length_ms{0};                       ///< The length of the song, or 0 when it is not known.
    f64 speed{1.0};                         ///< The speed: 1 is normal. A clock can use it between two positions.
};

/// Why the sound is lower. Each reason is separate, so that the end of one does not end a different one.
enum class LowerReason : u8 {
    host_talks,    ///< The host talks.
    singer_walks,  ///< A singer walks to the stage.
    quiz,          ///< A question of a quiz.
    handover,      ///< The other program takes the room.
};

/// The base class of the players of Floor and Vox. It has the order of the steps and the lower sound. A subclass gives
/// the playback. Call it from one thread, not from the audio thread.
///
/// libs/venue/tests/player_contract.hpp has the tests that each subclass must pass.
class VenuePlayer {
public:
    VenuePlayer(const VenuePlayer&) = delete;
    VenuePlayer& operator=(const VenuePlayer&) = delete;

    /// Destroys the object of the subclass.
    virtual ~VenuePlayer() = default;

    /// Gives the name of the program, for example "floor".
    [[nodiscard]] const std::string& app() const noexcept { return app_; }

    /// Prepares a song and stops at its start. Gives ErrorCode::conflict while a song plays.
    [[nodiscard]] Result<void> load(const PlayItem& item);

    /// Starts the song. Gives ErrorCode::conflict when the player is not ready.
    [[nodiscard]] Result<void> play();

    /// Fades the song and removes it. The player is then empty, or empty after the fade. Does nothing on an empty
    /// player.
    void stop(s64 fade_ms = 0);

    /// Makes the sound lower for a reason, in decibels. When there is more than one reason, the lowest sound counts.
    /// The value also applies to the next songs, until restore().
    void lower(LowerReason reason, f64 by_db);

    /// Ends the lower sound of a reason.
    void restore(LowerReason reason);

    /// Gives how much lower the sound is now, in decibels. 0 is the normal sound.
    [[nodiscard]] f64 lowered_db() const noexcept;

    /// Gives the state and the position.
    [[nodiscard]] PlayPosition position() const { return do_position(); }

protected:
    /// Takes the name of the program.
    explicit VenuePlayer(std::string_view app) : app_(app) {}

    /// Prepares a checked item. After this, do_position() gives PlayerState::ready.
    [[nodiscard]] virtual Result<void> do_load(const PlayItem& item) = 0;

    /// Starts the song that is ready.
    [[nodiscard]] virtual Result<void> do_play() = 0;

    /// Fades the song and removes it. The fade is 0 or more.
    virtual void do_stop(s64 fade_ms) = 0;

    /// Makes the sound lower by a value of 0 or more, with a short ramp and no click.
    virtual void do_lower(f64 by_db) = 0;

    /// Gives the state and the position.
    [[nodiscard]] virtual PlayPosition do_position() const = 0;

private:
    /// Sets the value of a reason, and tells the subclass when the result changes.
    void set_lower(LowerReason reason, f64 by_db);

    std::string app_;
    std::array<f64, 4> lower_db_{};  ///< One value for each LowerReason.
};

}  // namespace dc::venue
