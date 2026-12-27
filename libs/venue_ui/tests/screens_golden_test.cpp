// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the page of the screens. See golden_test.cpp for how to make new images.

#include <deckcast/app/application.hpp>

#include "db_test_util.hpp"
#include "golden_compare.hpp"
#include "screens_window.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::venue_screens::RoomScreens;
using dc::venue_screens::ScreenChoice;
using dc::venue_screens::ScreenShow;
namespace ui = dc::ui;

/// Draws the page of a program after some changes.
ui::Image draw_page(std::vector<ScreenShow> shows, ui::Theme theme, std::initializer_list<const char*> names,
                    const std::function<void(RoomScreens&)>& change) {
    const dc::db::test::TempDatabase file("screens_golden");
    test::ScreensWindow window(file.config(), std::move(shows), std::move(theme));
    window.pair(names);
    change(*window.room.screens);
    window.report();
    return dc::app::draw_root(window.root, {1100, 760}, 1.0F);
}

/// Checks the page in Vox, in dark mode, while the test song plays.
TEST(ScreensGolden, PageInVox) {
    const auto picture = draw_page(test::vox_shows(), ui::Theme::make(ui::Product::vox, ui::Mode::dark),
                                   {"Stage wall", "Bar screen", "Singer screen", "Entrance"}, [](RoomScreens& s) {
                                       (void)s.set_room({"The Anchor", "udp://239.1.1.1:5000", ""});
                                       ScreenChoice bar;
                                       bar.karaoke.layout = dc::client::KaraokeLayout::side_by_side;
                                       (void)s.choose("Bar screen", bar);
                                       (void)s.choose("Singer screen", {ScreenShow::lyrics, {}});
                                       (void)s.choose("Entrance", {ScreenShow::name, {}});
                                       s.start_test(1000);
                                   });
    ui::expect_golden(picture, DC_VENUE_UI_GOLDEN_DIR, "screens_vox_dark.png");
}

/// Checks the page in Floor, in light mode, with a message on one screen.
TEST(ScreensGolden, PageInFloor) {
    const auto picture = draw_page(test::floor_shows(), ui::Theme::make(ui::Product::floor, ui::Mode::light),
                                   {"LED wall", "Bar screen"}, [](RoomScreens& s) {
                                       (void)s.set_room({"The Anchor", "udp://239.1.1.1:5000", ""});
                                       s.send({"Last orders!", "The bar closes soon."}, "Bar screen", 0);
                                   });
    ui::expect_golden(picture, DC_VENUE_UI_GOLDEN_DIR, "screens_floor_light.png");
}

}  // namespace
