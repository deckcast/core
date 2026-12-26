// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the screens. To make new golden images after an intended change, run the tests with
// DC_UI_UPDATE_GOLDEN=1 and check the new PNG files in tests/golden before you commit them.

#include <deckcast/app/application.hpp>

#include "db_test_util.hpp"
#include "filler_window.hpp"
#include "golden_compare.hpp"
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
