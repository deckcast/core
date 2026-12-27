// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/screen_show.hpp>

#include <deckcast/client/screen_lyrics.hpp>

#include <array>
#include <cstdio>
#include <utility>

namespace dc::venue_screens {

namespace {

/// The lines of the test song. Each line takes five seconds.
constexpr std::array<const char*, 4> test_lines{"This is a test of the lyrics", "Each word lights up at its time",
                                                "Look from the back of the room", "Can you read the smallest line"};

/// Gives one content on the full screen.
std::vector<client::ScreenZone> full_screen(client::ZoneContent content) {
    return {{client::ZonePlace{}, std::move(content)}};
}

}  // namespace

/// Uses the name of the venue when the selected content gives no zone.
std::vector<client::ScreenZone> screen_zones(const ScreenChoice& choice, const RoomScene& scene) {
    std::vector<client::ScreenZone> zones;
    switch (choice.show) {
        case ScreenShow::song: zones = client::karaoke_zones(choice.karaoke, scene.video, scene.lyrics); break;
        case ScreenShow::lyrics:
            if (scene.lyrics) {
                zones = full_screen(*scene.lyrics);
            }
            break;
        case ScreenShow::video:
            if (scene.video) {
                zones = full_screen(*scene.video);
            }
            break;
        case ScreenShow::playing:
            if (scene.playing) {
                zones = full_screen(*scene.playing);
            }
            break;
        case ScreenShow::name: break;
        case ScreenShow::black: return {};
    }
    if (zones.empty() && !scene.name.empty()) {
        zones = full_screen(client::TextContent{scene.name, ""});
    }
    return zones;
}

/// Uses the full screen, because a guest reads the message from far away.
std::vector<client::ScreenZone> message_zones(const client::TextContent& message) {
    return full_screen(message);
}

/// Writes an LRC text, so that the words get their times from the usual reader.
client::LyricsContent test_lyrics() {
    std::string lrc;
    for (int at = 0; at < static_cast<int>(test_song_seconds); at += 5) {
        std::array<char, 16> time{};
        std::snprintf(time.data(), time.size(), "[%02d:%02d.00]", at / 60, at % 60);
        lrc += std::string(time.data()) + test_lines[static_cast<usize>(at / 5) % test_lines.size()] + "\n";
    }
    std::array<char, 16> end{};
    std::snprintf(end.data(), end.size(), "[%02d:00.00]", static_cast<int>(test_song_seconds) / 60);
    return client::lyrics_from_lrc(lrc + end.data() + "\n");
}

}  // namespace dc::venue_screens
