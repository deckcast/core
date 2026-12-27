// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/screen_show.hpp>

#include <gtest/gtest.h>

#include <string>
#include <variant>

namespace dc::venue_screens {
namespace {

using client::KaraokeLayout;
using client::LyricsContent;
using client::TextContent;
using client::VideoContent;

/// A scene with all its content.
RoomScene full_scene() {
    RoomScene scene;
    scene.name = "The Blue Note";
    scene.video = VideoContent{{client::MediaPlace::stream, "udp://239.1.1.1:5000"}, {}};
    scene.lyrics = client::ZoneContent(test_lyrics());
    scene.playing = TextContent{"Sing it", "Ana"};
    return scene;
}

/// Gives the title of a picture that has one text, or an empty text.
std::string title_of(const std::vector<client::ScreenZone>& zones) {
    const auto* text = zones.size() == 1 ? std::get_if<TextContent>(&zones[0].content) : nullptr;
    return text != nullptr ? text->title : "";
}

/// Each choice shows its own content.
TEST(ScreenShow, ShowsTheChoice) {
    const RoomScene scene = full_scene();
    ScreenChoice choice;
    choice.karaoke.layout = KaraokeLayout::video_window;
    const auto song = screen_zones(choice, scene);
    ASSERT_EQ(song.size(), 2U);
    EXPECT_TRUE(std::holds_alternative<LyricsContent>(song[0].content));
    EXPECT_TRUE(std::holds_alternative<VideoContent>(song[1].content));
    EXPECT_EQ(song[1].place, client::karaoke_places(choice.karaoke).video);

    const auto lyrics = screen_zones({ScreenShow::lyrics, {}}, scene);
    ASSERT_EQ(lyrics.size(), 1U);
    EXPECT_TRUE(std::holds_alternative<LyricsContent>(lyrics[0].content));
    const auto video = screen_zones({ScreenShow::video, {}}, scene);
    ASSERT_EQ(video.size(), 1U);
    EXPECT_TRUE(std::holds_alternative<VideoContent>(video[0].content));
    EXPECT_EQ(title_of(screen_zones({ScreenShow::playing, {}}, scene)), "Sing it");
    EXPECT_EQ(title_of(screen_zones({ScreenShow::name, {}}, scene)), "The Blue Note");
    EXPECT_TRUE(screen_zones({ScreenShow::black, {}}, scene).empty());
}

/// A screen with nothing to show gives the name of the venue. Only the choice "black" is black.
TEST(ScreenShow, ShowsTheNameWhenThereIsNothing) {
    RoomScene scene;
    scene.name = "The Blue Note";
    for (const ScreenShow show : {ScreenShow::song, ScreenShow::lyrics, ScreenShow::video, ScreenShow::playing}) {
        EXPECT_EQ(title_of(screen_zones({show, {}}, scene)), "The Blue Note");
        EXPECT_TRUE(screen_zones({show, {}}, RoomScene{}).empty());
    }
    EXPECT_TRUE(screen_zones({ScreenShow::black, {}}, scene).empty());
}

/// The test song fills its time with no gap, and its lines are in their order.
TEST(ScreenShow, TestSongFillsItsTime) {
    const LyricsContent lyrics = test_lyrics();
    ASSERT_EQ(lyrics.lines.size(), 12U);
    f64 time = 0.0;
    for (const auto& line : lyrics.lines) {
        ASSERT_GT(line.words.size(), 3U);
        EXPECT_DOUBLE_EQ(line.words.front().start, time);
        EXPECT_GT(line.end, line.words.back().start);
        time += 5.0;
    }
    EXPECT_LE(lyrics.lines.back().end, test_song_seconds);
}

}  // namespace
}  // namespace dc::venue_screens
