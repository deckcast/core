// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the screens. To make new golden images after an intended change, run the tests with
// DC_UI_UPDATE_GOLDEN=1 and check the new PNG files in tests/golden before you commit them.

#include <deckcast/app/application.hpp>

#include "db_test_util.hpp"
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

}  // namespace
