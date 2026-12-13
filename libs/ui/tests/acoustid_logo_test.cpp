// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the AcoustID logo: its place in the box, its colors in both modes, and the widget size.

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

#include <cstdlib>

namespace dc::ui {
namespace {

/// Draws the logo into a box of 400 by 200 on a background, and gives the pixels.
Image render(Mode mode, Color background) {
    SoftwareSurface s({400, 200});
    Painter& p = s.begin();
    p.fill_rect({0, 0, 400, 200}, background);
    draw_acoustid_logo(p, {0, 0, 400, 200}, mode);
    s.end();
    return s.to_image();
}

/// Counts the pixels of a color, with a small tolerance for the edges.
int count_near(const Image& img, Color c, int x0, int x1) {
    int n = 0;
    for (int y = 0; y < img.height; ++y) {
        for (int x = x0; x < x1; ++x) {
            const Color p = img.at(x, y);
            if (std::abs(p.r - c.r) < 12 && std::abs(p.g - c.g) < 12 && std::abs(p.b - c.b) < 12) {
                ++n;
            }
        }
    }
    return n;
}

}  // namespace

/// The logo fills the width of a wide box, in the middle: "Acoust" in the text color on the left,
/// "id" in red on the right, and nothing above or below it.
TEST(AcoustIdLogo, FitsTheBoxWithItsColors) {
    const Color white = Color::hex(0xFFFFFF);
    const Image light = render(Mode::light, white);
    const Color black = acoustid_text_color(Mode::light);
    const Color red = Color::hex(acoustid_red);
    EXPECT_GT(count_near(light, black, 0, 300), 2000);
    EXPECT_EQ(count_near(light, red, 0, 280), 0);
    EXPECT_GT(count_near(light, red, 300, 400), 500);
    // The logo is 400 wide and about 83 high, in the middle: the top and bottom rows stay empty.
    for (int x = 0; x < 400; ++x) {
        EXPECT_EQ(light.at(x, 2), white);
        EXPECT_EQ(light.at(x, 197), white);
    }

    const Image dark = render(Mode::dark, Color::hex(0x0E0F13));
    EXPECT_GT(count_near(dark, acoustid_text_color(Mode::dark), 0, 300), 2000);
    EXPECT_GT(count_near(dark, red, 300, 400), 500);
}

/// The widget is as wide as the aspect ratio of the logo, and has a name for screen readers.
TEST(AcoustIdLogo, WidgetSize) {
    Root root(test::floor_dark());
    AcoustIdLogo logo(30);
    const Size size = logo.measure(root.context(), {1000, 1000});
    EXPECT_NEAR(size.width, 30 * acoustid_logo_aspect, 0.01);
    EXPECT_FLOAT_EQ(size.height, 30);
    EXPECT_EQ(logo.accessible_name(), "AcoustID logo");
    EXPECT_EQ(logo.role(), Role::image);
}

}  // namespace dc::ui
