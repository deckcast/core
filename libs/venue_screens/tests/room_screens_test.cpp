// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/room_screens.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "db_test_util.hpp"
#include "room_fixture.hpp"

namespace dc::venue_screens {
namespace {

using client::TextContent;

/// Tells in one word what a picture shows.
std::string word_for(const std::vector<client::ScreenZone>& zones) {
    std::string words;
    for (const client::ScreenZone& zone : zones) {
        const auto* text = std::get_if<TextContent>(&zone.content);
        const std::string word = text != nullptr                                                 ? text->title
                                 : std::holds_alternative<client::QuestionContent>(zone.content) ? "question"
                                 : std::holds_alternative<client::VideoContent>(zone.content)    ? "video"
                                 : std::holds_alternative<client::LyricsContent>(zone.content)   ? "lyrics"
                                                                                                 : "file";
        words += (words.empty() ? "" : "+") + word;
    }
    return words.empty() ? "black" : words;
}

/// The screens of a room that has a name.
class RoomScreensTest : public testing::Test {
protected:
    /// Gives the room its name.
    void SetUp() override {
        ASSERT_TRUE(room_.screens);
        ASSERT_TRUE(room_.screens->set_room({"Venue", "", ""}).ok());
    }

    /// Gives what each screen shows at a time, for example "Bar:lyrics Stage:black".
    std::string shows(s64 now_ms = 1000) {
        const auto view = room_.screens->view(now_ms);
        std::string text;
        for (const RoomScreen& screen : view.value().screens) {
            text += (text.empty() ? "" : " ") + screen.info.name + ":" + word_for(screen.zones);
        }
        return text;
    }

    db::test::TempDatabase file_{"room_screens"};
    test::Room room_{file_.config(), {ScreenShow::song, {}}};
};

/// A new screen shows the first choice. A wrong code changes nothing.
TEST_F(RoomScreensTest, PairsAScreen) {
    EXPECT_EQ(room_.screens->pair("ZZZZ-9999", "Bar").error().code, ErrorCode::not_found);
    EXPECT_FALSE(room_.pair("Bar").empty());
    const RoomView view = room_.screens->view(1000).value();
    ASSERT_EQ(view.screens.size(), 1U);
    EXPECT_EQ(view.screens[0].choice, (ScreenChoice{ScreenShow::song, {}}));
    EXPECT_EQ(view.room.name, "Venue");
    EXPECT_EQ(shows(), "Bar:Venue");
}

/// The view counts the new screens that show a code.
TEST_F(RoomScreensTest, CountsWaitingScreens) {
    const server::test::ScreenOffer offer(*room_.web, room_.desk, test::code);
    EXPECT_EQ(room_.screens->view(1000).value().waiting, 1U);
}

/// Each screen has a choice of its own, which a restart and a new pairing with the same name keep. A removed screen
/// loses it.
TEST_F(RoomScreensTest, KeepsTheChoiceOfAName) {
    room_.pair("Bar");
    room_.pair("Stage");
    room_.screens->set_lyrics(client::ZoneContent(test_lyrics()));
    ASSERT_TRUE(room_.screens->choose("Bar", {ScreenShow::black, {}}).ok());
    EXPECT_EQ(shows(), "Bar:black Stage:lyrics");
    room_.restart();
    EXPECT_EQ(shows(), "Bar:black Stage:Venue");
    room_.pair("Bar");
    EXPECT_EQ(shows(), "Stage:Venue Bar:black");
    const s64 id = room_.screens->view(1000).value().screens[1].info.id;
    ASSERT_TRUE(room_.screens->remove(id).ok());
    EXPECT_FALSE(room_.screens->remove(999).ok());
    room_.pair("Bar");
    EXPECT_EQ(shows(), "Stage:Venue Bar:Venue");
    ASSERT_TRUE(room_.screens->choose_all({ScreenShow::black, {}}).ok());
    room_.restart();
    EXPECT_EQ(shows(), "Stage:black Bar:black");
}

/// A video that cannot open does not stop the room. The page gets the reason, and the backup plays.
TEST_F(RoomScreensTest, OpensTheVideos) {
    room_.pair("Bar");
    ASSERT_TRUE(room_.screens->choose("Bar", {ScreenShow::video, {}}).ok());
    ASSERT_TRUE(room_.screens->set_room({"Venue", "udp://239.1.1.1:5000", ""}).ok());
    EXPECT_EQ(shows(), "Bar:video");
    EXPECT_EQ(room_.screens->view(1000).value().problem, "");

    ASSERT_TRUE(room_.screens->set_room({"Venue", "/no/such/file.mp4", ""}).ok());
    EXPECT_EQ(shows(), "Bar:Venue");
    EXPECT_NE(room_.screens->view(1000).value().problem, "");
    ASSERT_TRUE(room_.screens->set_room({"Venue", "telnet://x", ""}).ok());
    EXPECT_NE(room_.screens->view(1000).value().problem.find("telnet://x"), std::string::npos);

    std::filesystem::path loop = file_.path();
    loop += ".mp4";
    ASSERT_TRUE(write_file_atomic(loop, std::string_view("video")).ok());
    ASSERT_TRUE(room_.screens->set_room({"Venue", "/no/such/file.mp4", path_to_utf8(loop)}).ok());
    EXPECT_EQ(shows(), "Bar:video");
    std::filesystem::remove(loop);
}

/// A message covers the choice until its end, on one screen or on all of them. The names cover the messages.
TEST_F(RoomScreensTest, ShowsMessages) {
    room_.pair("Bar");
    room_.pair("Stage");
    room_.screens->send({"Last orders", "The bar closes soon."}, "Bar", 5000);
    EXPECT_EQ(shows(4999), "Bar:Last orders Stage:Venue");
    EXPECT_TRUE(room_.screens->view(4999).value().message);
    room_.screens->show_names(4000);
    EXPECT_EQ(shows(3999), "Bar:Bar Stage:Stage");
    EXPECT_EQ(shows(4000), "Bar:Last orders Stage:Venue");
    EXPECT_EQ(shows(5000), "Bar:Venue Stage:Venue");
    EXPECT_FALSE(room_.screens->view(5000).value().message);

    room_.screens->send({"One", ""}, "Bar", 0);
    room_.screens->send({"Quiz at nine", ""}, "", 0);
    EXPECT_EQ(shows(9'000'000), "Bar:Quiz at nine Stage:Quiz at nine");
    room_.screens->set_black(true);
    EXPECT_EQ(shows(), "Bar:black Stage:black");
    EXPECT_TRUE(room_.screens->view(1000).value().black);
    room_.screens->set_black(false);
    EXPECT_EQ(shows(), "Bar:Quiz at nine Stage:Quiz at nine");
    room_.screens->end_messages();
    EXPECT_EQ(shows(), "Bar:Venue Stage:Venue");
}

/// The quiz replaces the choices of the staff, but not a black screen and not a message.
TEST_F(RoomScreensTest, ShowsTheQuiz) {
    room_.pair("Bar");
    room_.pair("Stage");
    ASSERT_TRUE(room_.screens->choose("Stage", {ScreenShow::black, {}}).ok());
    room_.screens->set_quiz(client::QuestionContent{"Question 1 of 2", "Name it", {"A", "B"}});
    EXPECT_EQ(shows(), "Bar:question Stage:black");
    room_.screens->send({"Taxi", ""}, "", 5000);
    EXPECT_EQ(shows(), "Bar:Taxi Stage:Taxi");
    EXPECT_EQ(shows(5000), "Bar:question Stage:black");
    room_.screens->set_quiz(std::nullopt);
    EXPECT_EQ(shows(), "Bar:Venue Stage:black");
}

/// The test song plays for its time, and a song of the program ends it.
TEST_F(RoomScreensTest, PlaysTheTestSong) {
    const std::string token = room_.pair("Bar");
    const auto screen = room_.connect(token);
    ASSERT_EQ(screen->sent.wait(1).size(), 1U);  // The server opens the connection on a different thread.
    room_.screens->start_test(1000);
    EXPECT_TRUE(room_.screens->view(60'999).value().testing);
    EXPECT_EQ(shows(60'999), "Bar:lyrics");
    EXPECT_EQ(shows(61'000), "Bar:Venue");
    EXPECT_FALSE(room_.screens->view(61'000).value().testing);

    room_.screens->start_test(1000);
    room_.screens->set_song({12.0, 100, 1.0});
    room_.screens->end_test();
    // The screen gets the time of the program back, not the time of the test.
    const auto sent = screen->sent.wait(9);
    client::SongTime last;
    for (const std::string& message : sent) {
        const auto read = client::read_screen_message(message).value();
        if (const auto* song = std::get_if<client::SongTime>(&read)) {
            last = *song;
        }
    }
    EXPECT_EQ(last, (client::SongTime{12.0, 100, 1.0}));

    room_.screens->start_test(1000);
    room_.screens->set_lyrics({});
    EXPECT_EQ(shows(), "Bar:Venue");
}

/// The screens get a picture only when it changes, because the page reads the view each second.
TEST_F(RoomScreensTest, SendsOnlyChanges) {
    const std::string token = room_.pair("Bar");
    const auto screen = room_.connect(token);
    ASSERT_EQ(screen->sent.wait(1).size(), 1U);
    for (s64 now = 0; now < 5; ++now) {
        ASSERT_TRUE(room_.screens->view(now * 1000).ok());
    }
    room_.screens->set_playing(TextContent{"Song", "Ana"});  // The screen does not show it.
    ASSERT_TRUE(room_.screens->choose("Bar", {ScreenShow::playing, {}}).ok());
    const auto sent = screen->sent.wait(2);
    ASSERT_EQ(sent.size(), 2U);
    const auto layout = std::get<client::ScreenLayout>(client::read_screen_message(sent[1]).value());
    EXPECT_EQ(word_for(layout.zones), "Song");
}

/// The files of the next song go to the screens before it starts.
TEST_F(RoomScreensTest, PreparesTheNextSong) {
    const std::string token = room_.pair("Bar");
    const auto screen = room_.connect(token);
    ASSERT_EQ(screen->sent.wait(1).size(), 1U);
    const client::ScreenMedia next{client::MediaPlace::stream, "http://10.0.0.1/next.mp4"};
    room_.screens->set_lyrics({}, {next});
    const auto sent = screen->sent.wait(2);
    ASSERT_EQ(sent.size(), 2U);
    const auto layout = std::get<client::ScreenLayout>(client::read_screen_message(sent[1]).value());
    EXPECT_EQ(layout.prepare, std::vector{next});
}

}  // namespace
}  // namespace dc::venue_screens
