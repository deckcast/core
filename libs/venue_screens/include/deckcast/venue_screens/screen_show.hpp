// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// What each screen of the room shows: the choice of the staff for one screen, and the things that all the screens
/// share. The functions make the zones that go to the screen player.

#include <deckcast/base/types.hpp>
#include <deckcast/client/karaoke_layout.hpp>
#include <deckcast/client/screen_message.hpp>

#include <optional>
#include <string>
#include <vector>

namespace dc::venue_screens {

/// What a screen shows. The numbers are in the database: do not change them.
enum class ScreenShow : u8 {
    song = 0,     ///< The video of the room and the lyrics of the song, in one of the karaoke layouts.
    lyrics = 1,   ///< Only the lyrics, for example on the screen of the singer.
    video = 2,    ///< Only the video of the room.
    playing = 3,  ///< The song that plays, or the singers.
    name = 4,     ///< The name of the venue.
    black = 5,    ///< Nothing.
};

/// The choice for one screen.
struct ScreenChoice {
    ScreenShow show{ScreenShow::song};  ///< What it shows.
    client::KaraokeSettings karaoke;    ///< The layout for ScreenShow::song.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenChoice&) const = default;
};

/// What the program has for the screens now. A value that is empty does not show.
struct RoomScene {
    std::string name;                            ///< The name of the venue.
    std::optional<client::VideoContent> video;   ///< The video of the room.
    std::optional<client::ZoneContent> lyrics;   ///< The lyrics, the CD+G graphics or the karaoke video of the song.
    std::optional<client::TextContent> playing;  ///< The song that plays, or the singers.
    std::vector<client::ScreenMedia> prepare;    ///< The files of the next song, which the screens copy early.
};

/// Makes the zones of a screen. A screen whose content is not there now shows the name of the venue, so that only
/// ScreenShow::black gives a black screen. A venue with no name is also black.
[[nodiscard]] std::vector<client::ScreenZone> screen_zones(const ScreenChoice& choice, const RoomScene& scene);

/// Makes a zone with one content on the full screen, for example a message.
[[nodiscard]] std::vector<client::ScreenZone> full_screen(client::ZoneContent content);

/// The length of the test song in seconds.
inline constexpr f64 test_song_seconds = 60.0;

/// Gives the lyrics of the test song. The staff uses them to check the layouts before the night.
[[nodiscard]] client::LyricsContent test_lyrics();

}  // namespace dc::venue_screens
