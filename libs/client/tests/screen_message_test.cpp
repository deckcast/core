// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/screen_message.hpp>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace dc::client {
namespace {

/// A layout with each content.
ScreenLayout full_layout() {
    ScreenLayout layout;
    layout.number = 7;
    ZonePlace window{{0.6, 0.5, 0.4, 0.5}, ZoneAnchor::bottom_right, 0.03, 2.4, true};
    layout.zones = {
        {{}, VideoContent{{MediaPlace::stream, "udp://239.1.1.1:5000"}, ScreenMedia{MediaPlace::screen, "Loop.mp4"}}},
        {window, LyricsContent{{{{{"Hello", 1.0}, {"world", 1.5}}, 2.0}, {{{"Again", 3.25}}, 4.0}}}},
        {window, SongFileContent{{MediaPlace::program, "0a1b.cdg"}}},
        {{}, TextContent{"Next: Ana", "Song \"One\""}},
        {{},
         QuestionContent{
             "Question 1", "Name it", {"A", "B", "C"}, 1'790'000'000'123'456'789, 1'790'000'015'123'456'789}},
        {{}, QuestionContent{"Question 2", "Which?", {"A", "B"}, 5, 9, 1, {3, 14}}},
    };
    layout.prepare = {{MediaPlace::program, "77aa.mp4"}};
    return layout;
}

/// Reads a layout from a message, or gives an empty one.
ScreenLayout layout_of(std::string_view message) {
    const auto read = read_screen_message(message);
    EXPECT_TRUE(read.ok()) << message;
    const auto* layout = read ? std::get_if<ScreenLayout>(&read.value()) : nullptr;
    return layout != nullptr ? *layout : ScreenLayout{};
}

/// All the values come back.
TEST(ScreenMessage, GoAndComeBack) {
    EXPECT_EQ(layout_of(to_message(full_layout())), full_layout());
    const SongTime song{12.5, 1'790'000'000'123'456'789, 1.0};
    EXPECT_EQ(read_screen_message(to_message(song)).value(), ScreenMessage(song));
    ScreenState state{7, "1.0", 1920, 1080, 59.9, 3, 61.5, std::nullopt, {"The stream is lost."}};
    EXPECT_EQ(read_screen_state(to_message(state)).value(), state);
    state.temperature.reset();
    state.load = 0.5;
    EXPECT_EQ(read_screen_state(to_message(state)).value(), state);
}

/// The position moves with the speed.
TEST(ScreenMessage, SongPosition) {
    EXPECT_DOUBLE_EQ((SongTime{10.0, 1'000'000'000, 1.0}).position_at(3'500'000'000), 12.5);
    EXPECT_DOUBLE_EQ((SongTime{10.0, 1'000'000'000, 0.0}).position_at(3'500'000'000), 10.0);
    EXPECT_DOUBLE_EQ((SongTime{10.0, 2'000'000'000, 1.0}).position_at(1'000'000'000), 9.0);
}

/// An old screen ignores the messages and the contents that it does not know, and shows the other zones.
TEST(ScreenMessage, NewerProgram) {
    EXPECT_TRUE(std::holds_alternative<std::monostate>(read_screen_message(R"({"type":"dance"})").value()));
    const auto layout = layout_of(R"({"type":"layout","number":1,"new":[],"zones":[
        {"area":[0,0,1,1],"content":{"kind":"hologram"}},
        {"area":[0,0,1,1],"anchor":"middle","content":{"kind":"text","title":"A","size":3}}]})");
    ASSERT_EQ(layout.zones.size(), 1U);
    EXPECT_EQ(layout.zones[0].content, ZoneContent(TextContent{"A", ""}));
    EXPECT_EQ(layout.zones[0].place.anchor, ZoneAnchor::center);
}

/// A message with a mistake gives an error and no half picture.
TEST(ScreenMessage, Mistakes) {
    for (const std::string_view content : {
             R"({"kind":"video"})",
             R"({"kind":"video","video":{"stream":"file:///etc/passwd"}})",
             R"({"kind":"video","video":{"screen":"../secret"}})",
             R"({"kind":"video","video":{"stream":"udp://a:1"},"backup":5})",
             R"({"kind":"song-file","file":{"program":"a/b"}})",
             R"({"kind":"text","title":5})",
             R"({"kind":"lyrics","lines":[{"end":1,"words":[[2,"late"]]}]})",
             R"({"kind":"lyrics","lines":[{"end":3,"words":[[2]]}]})",
             R"({"kind":"lyrics","lines":[{"end":3,"words":[["2","x"]]}]})",
             R"({"kind":"lyrics","lines":[{"words":[]}]})",
             R"({"kind":"lyrics","lines":[5]})",
             R"({"kind":"question","choices":["a","b","c","d","e"]})",
             R"({"kind":"question","choices":["a",5]})",
             R"({"kind":"question","choices":["a","b"],"right":2})",
             R"({"kind":"question","choices":["a","b"],"right":-1})",
             R"({"kind":"question","choices":["a","b"],"right":0,"counts":[1,-1]})",
             R"({"kind":"question","choices":["a","b"],"opens":"now"})",
         }) {
        const auto message = R"({"type":"layout","zones":[{"area":[0,0,1,1],"content":)" + std::string(content) + "}]}";
        EXPECT_FALSE(read_screen_message(message).ok()) << message;
    }
    for (const std::string_view place : {R"("area":[0,0,1])", R"("area":[0,0,1.2,1])", R"("area":[0,0,0,1])",
                                         R"("area":[0,0,"1",1])", R"("x":1)", R"("area":[0,0,1,1],"margin":-1)"}) {
        const auto message =
            R"({"type":"layout","zones":[{)" + std::string(place) + R"(,"content":{"kind":"text","title":"A"}}]})";
        EXPECT_FALSE(read_screen_message(message).ok()) << message;
    }
    ScreenLayout many;
    many.zones.assign(max_zones + 1, ScreenZone{{}, TextContent{"A", ""}});
    EXPECT_FALSE(read_screen_message(to_message(many)).ok());
    EXPECT_FALSE(read_screen_message(R"({"type":"layout","prepare":[{"program":"a/b"}]})").ok());
    for (const std::string_view message :
         {"", "x", "[]", "null", R"({"type":5})", R"({"type":"song","at":-1})", R"({"type":"song","speed":9})",
          R"({"type":"layout","number":1.5})", R"({"type":"layout","zones":{}})"}) {
        EXPECT_FALSE(read_screen_message(message).ok()) << message;
        EXPECT_FALSE(read_screen_state(message).ok()) << message;
    }
    EXPECT_FALSE(read_screen_state(R"({"type":"state","width":-1})").ok());
    EXPECT_FALSE(read_screen_state(R"({"type":"state","errors":[1]})").ok());
}

/// A message that was cut at any place, or that has one changed byte, never stops the program.
TEST(ScreenMessage, DamagedMessages) {
    const std::string message = to_message(full_layout());
    for (usize i = 0; i < message.size(); ++i) {
        EXPECT_FALSE(read_screen_message(std::string_view(message).substr(0, i)).ok()) << i;
        for (const char c : {'0', '"', '[', '\xff'}) {
            std::string changed = message;
            changed[i] = c;
            (void)read_screen_message(changed);  // Only the end of the call matters here.
        }
    }
}

/// A text of a person is a stream or a file on the screen, and it cannot leave the folder of the videos.
TEST(ScreenMessage, Media) {
    EXPECT_EQ(screen_media("udp://239.1.1.1:5000"), (ScreenMedia{MediaPlace::stream, "udp://239.1.1.1:5000"}));
    EXPECT_EQ(screen_media("Bar loop.mp4"), (ScreenMedia{MediaPlace::screen, "Bar loop.mp4"}));
    for (const char* wrong :
         {"", "file:///a", "concat://a", "udp://", "/etc/passwd", "a\\b", ".hidden", "C:x", "a\nb"}) {
        EXPECT_FALSE(screen_media(wrong).has_value()) << wrong;
    }
}

}  // namespace
}  // namespace dc::client
