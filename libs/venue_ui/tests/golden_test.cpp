// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the screens. To make new golden images after an intended change, run the tests with
// DC_UI_UPDATE_GOLDEN=1 and check the new PNG files in tests/golden before you commit them.

#include <deckcast/app/application.hpp>

#include "db_test_util.hpp"
#include "filler_window.hpp"
#include "golden_compare.hpp"
#include "guest_page_window.hpp"
#include "quiz_page_window.hpp"
#include "sample_night.hpp"

#include <gtest/gtest.h>

namespace {

using namespace dc::venue_ui;
namespace ui = dc::ui;

/// Draws the page of a program with the sample night.
ui::Image draw_page(const char* app, ui::Theme theme, dc::s64 minutes, bool hours_24) {
    const dc::db::test::TempDatabase file("venue_ui_golden");
    dc::db::Config config;
    config.file = file.path();
    {
        auto store = dc::venue::NightStore::open(config, "test");
        test::add_sample(*store.value());
    }
    test::PageWindow window(app, config, minutes, std::move(theme), hours_24);
    window.tick();
    return dc::app::draw_root(window.root, {1100, 620}, 1.0F);
}

/// Checks the page in Vox, in dark mode, before the quiz.
TEST(VenueGolden, NightInVox) {
    ui::expect_golden(draw_page("vox", ui::Theme::make(ui::Product::vox, ui::Mode::dark), 162, false),
                      DC_VENUE_UI_GOLDEN_DIR, "night_vox_dark.png");
}

/// Checks the page in Floor, in light mode, when the karaoke is late.
TEST(VenueGolden, NightInFloor) {
    ui::expect_golden(draw_page("floor", ui::Theme::make(ui::Product::floor, ui::Mode::light), 242, true),
                      DC_VENUE_UI_GOLDEN_DIR, "night_floor_light.png");
}

/// Checks the page of the filler music, with a song and the next singer.
TEST(VenueGolden, FillerInVox) {
    test::FillerWindow window(ui::Theme::make(ui::Product::vox, ui::Mode::dark));
    FillerView view;
    view.song = test::song(1, "September", "Earth, Wind & Fire");
    view.rest_ms = 45'000;
    view.next_singer = "Dev, Mr. Brightside";
    view.pool_songs = 184;
    window.page.show(view);
    ui::expect_golden(dc::app::draw_root(window.root, {1100, 620}, 1.0F), DC_VENUE_UI_GOLDEN_DIR,
                      "filler_vox_dark.png");
}

/// Checks the page of the staff, with two songs of the guests.
TEST(VenueGolden, GuestModeInFloor) {
    test::GuestModeWindow window(ui::Theme::make(ui::Product::floor, ui::Mode::light));
    window.page.show({{"screen", test::song(1, "Night Ferry", "Lumen Coast"), 0},
                      {"screen", test::song(3, "Late Shift", "Ana Ferro"), 0}},
                     true, 412);
    ui::expect_golden(dc::app::draw_root(window.root, {1100, 620}, 1.0F), DC_VENUE_UI_GOLDEN_DIR,
                      "guest_mode_floor_light.png");
}

/// Checks the staff page of the phones, with a hidden message, a message on the screens and the QR code.
TEST(VenueGolden, GuestPageInFloor) {
    const dc::db::test::TempDatabase file("venue_ui_golden");
    dc::db::Config config;
    config.file = file.path();
    test::GuestPageWindow window(config, ui::Theme::make(ui::Product::floor, ui::Mode::dark));
    const auto shown = window.send("a", "Maya", "Happy 30th Rosa!");
    ASSERT_TRUE(window.server.guests->set_state(window.night, shown.id, dc::venue::TextState::shown, window.now).ok());
    window.send("b", "Jon", "Shout out to table 4");
    window.send("c", "", "a darn text", dc::venue::TextProblem::blocked_word);
    window.page.show_address("http://192.168.1.20:8080/tonight");
    window.page.show_phones(46);
    window.tick();
    window.select(0);
    ui::expect_golden(dc::app::draw_root(window.root, {1100, 760}, 1.0F), DC_VENUE_UI_GOLDEN_DIR,
                      "guest_page_floor_dark.png");
}

/// Checks the page of the quiz host with a theme, while the guests answer the third question.
void expect_quiz_page(const ui::Theme& theme, const char* golden) {
    const dc::db::test::TempDatabase file("venue_ui_golden");
    dc::db::Config config;
    config.file = file.path();
    test::QuizPageWindow window(config, theme);
    window.add_round({test::written("Which band had seven number one songs?", {"The Lumen Coast", "Night Ferry"}),
                      test::written("What year is this from?", {"1984", "1979", "1991", "1988"}),
                      test::written("Name this song", {"Late Shift", "Lowlands Dub", "Harbor Lights", "Paper Moon"}),
                      test::written("Finish the lyric: Under the neon light", {"we sing", "we wait"}, 20'000)});
    ASSERT_TRUE(window.click("Start the round"));
    const std::vector<const char*> names{"Priya", "Big Mike", "Jordan", "Dev", "Alexis"};
    for (dc::s64 question = 0; question < 3; ++question) {
        window.run(question == 0 ? 8000 : 10'900);
        for (dc::usize i = 0; i < names.size(); ++i) {
            window.run(500);
            window.answer(names[i], (static_cast<dc::s64>(i) + question) % 4 == 3 ? 1 : 0);
        }
        window.run(500);
        if (question < 2) {
            ASSERT_TRUE(window.click("Show the answer now"));
        }
    }
    window.select("Questions of the round", 3);
    window.layout();
    ui::expect_golden(dc::app::draw_root(window.root, {1200, 860}, 1.0F), DC_VENUE_UI_GOLDEN_DIR, golden);
}

/// Checks the page of the quiz host in the two programs.
TEST(VenueGolden, QuizInBothPrograms) {
    expect_quiz_page(ui::Theme::make(ui::Product::vox, ui::Mode::dark), "quiz_vox_dark.png");
    expect_quiz_page(ui::Theme::make(ui::Product::floor, ui::Mode::light), "quiz_floor_light.png");
}

/// Checks the screen of the guests, after a guest added a song.
TEST(VenueGolden, GuestScreenInFloor) {
    test::GuestWindow window(ui::Theme::make(ui::Product::floor, ui::Mode::dark));
    window.select(2);
    ASSERT_TRUE(window.click("Add the song to the list"));
    window.select(3);
    window.screen.show(test::song(9, "Lowlands Dub", "Mira Tal"));
    ui::expect_golden(dc::app::draw_root(window.root, {900, 620}, 1.0F), DC_VENUE_UI_GOLDEN_DIR,
                      "guest_screen_floor_dark.png");
}

}  // namespace
