// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the brand marks: the names, the colors, and the pixels of the drawn marks.

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

constexpr f32 kSide = 200;

/// Draws a mark into a new surface of kSide by kSide on the night color, and gives the pixels.
Image render(Mark mark, Mode mode, bool icon = false) {
    SoftwareSurface s({kSide, kSide});
    Painter& p = s.begin();
    p.fill_rect({0, 0, kSide, kSide}, Color::hex(0x0E0F13));
    if (icon) {
        draw_app_icon(p, mark, {0, 0, kSide, kSide}, mode);
    } else {
        draw_mark(p, mark, {0, 0, kSide, kSide}, mode);
    }
    s.end();
    return s.to_image();
}

/// Gives the pixel at a point of the 500 by 500 design grid, inside the group of the product marks.
Color mark_pixel(const Image& img, f32 x, f32 y) {
    const f32 k = kSide / 500.0f;
    const f32 gx = 250 + (x - 266) * 0.9f;
    const f32 gy = 250 + (y - 250) * 0.9f;
    return img.at(static_cast<int>(gx * k), static_cast<int>(gy * k));
}

/// Checks that the product names give their marks, in any case and with any separator.
TEST(Brand, MarkForName) {
    EXPECT_EQ(mark_for_name("DeckCast Label"), Mark::label);
    EXPECT_EQ(mark_for_name("deckcast-dub-cli"), Mark::dub);
    EXPECT_EQ(mark_for_name("DeckCast Keep server"), Mark::keep);
    EXPECT_EQ(mark_for_name("ROLL"), Mark::roll);
    EXPECT_EQ(mark_for_name("DeckCast core"), Mark::core);
    EXPECT_EQ(mark_for_name("DeckCast"), Mark::deckcast);
    EXPECT_EQ(mark_for_name("Labelled thing"), std::nullopt);
    EXPECT_EQ(mark_for_name(""), std::nullopt);
}

/// Checks the colors of the brand canvas, and that the theme products give the same colors.
TEST(Brand, Colors) {
    EXPECT_EQ(mark_color(Mark::roll, Mode::dark), Color::hex(0x1FC7D4));
    EXPECT_EQ(mark_color(Mark::roll, Mode::light), Color::hex(0x08717A));
    EXPECT_EQ(mark_color(Mark::keep, Mode::dark), Color::hex(0x9B7BFF));
    EXPECT_EQ(mark_color(Mark::keep, Mode::light), Color::hex(0x5B3FD1));
    EXPECT_EQ(mark_color(Mark::core, Mode::dark), Color::hex(0xF4EFE6));
    for (const Product p :
         {Product::deckcast, Product::air, Product::floor, Product::dub, Product::label, Product::vox, Product::roll}) {
        for (const Mode m : {Mode::dark, Mode::light}) {
            EXPECT_EQ(mark_color(mark_for(p), m), product_color(p, m));
        }
    }
    EXPECT_STREQ(to_string(Mark::floor), "Floor");
}

/// Checks the pixels of a product mark: the label in the product color, the spindle hole, the vinyl, and the first
/// emission shape.
TEST(Brand, ProductMarkPixels) {
    const Image label = render(Mark::label, Mode::dark);
    EXPECT_EQ(mark_pixel(label, 230, 250), Color::hex(0xFFC21A));  // the label
    EXPECT_EQ(mark_pixel(label, 200, 250), Color::hex(0x0E0F13));  // the spindle hole
    EXPECT_EQ(mark_pixel(label, 200, 140), Color::hex(0x1C1E25));  // the vinyl between two grooves
    EXPECT_EQ(mark_pixel(label, 420, 196), Color::hex(0xFFC21A));  // the first tag line
    const Image light = render(Mark::label, Mode::light);
    EXPECT_EQ(mark_pixel(light, 230, 250), Color::hex(0x8A5E00));
}

/// Checks the pixels of the Dub flames: the ember outer shape, the yellow core, and a faded third flame.
TEST(Brand, DubFlamePixels) {
    const Image img = render(Mark::dub, Mode::dark);
    EXPECT_EQ(mark_pixel(img, 230, 250), Color::hex(0xFF7A45));  // the label
    EXPECT_EQ(mark_pixel(img, 376, 235), Color::hex(0xFF7A45));  // the outer shape of the first flame
    EXPECT_EQ(mark_pixel(img, 376, 290), Color::hex(0xFFD23F));  // the core of the first flame
    const Color third = mark_pixel(img, 466, 230);               // the outer shape of the third flame, at 35 %
    EXPECT_LT(third.r, 0xFF);
    EXPECT_GT(third.r, third.b);
    const Image light = render(Mark::dub, Mode::light);
    EXPECT_EQ(mark_pixel(light, 230, 250), Color::hex(0xB9420F));
}

/// Checks the pixels of the Keep and Roll marks, which do not use the record.
TEST(Brand, KeepAndRollPixels) {
    const Image keep = render(Mark::keep, Mode::dark);
    EXPECT_EQ(mark_pixel(keep, 225, 250), Color::hex(0x9B7BFF));  // the hub
    EXPECT_EQ(mark_pixel(keep, 400, 192), Color::hex(0x9B7BFF));  // the first shelf
    const Image roll = render(Mark::roll, Mode::dark);
    EXPECT_EQ(mark_pixel(roll, 220, 250), Color::hex(0x1FC7D4));  // the hub
    EXPECT_EQ(mark_pixel(roll, 200, 170), Color::hex(0x0E0F13));  // the top cut-out
    EXPECT_EQ(mark_pixel(roll, 366, 250), Color::hex(0x1FC7D4));  // the first frame
    EXPECT_EQ(mark_pixel(roll, 464, 250), Color::hex(0xF4EFE6));  // the film strip
}

/// Checks the DeckCast symbol: the orange label in the middle and the inner on-air arc on the left.
TEST(Brand, SymbolPixels) {
    const Image img = render(Mark::deckcast, Mode::dark);
    const f32 k = kSide / 500.0f;
    EXPECT_EQ(img.at(static_cast<int>(280 * k), static_cast<int>(250 * k)), Color::hex(0xFF5A1F));
    EXPECT_EQ(img.at(static_cast<int>(95 * k), static_cast<int>(250 * k)), Color::hex(0xFF5A1F));
    EXPECT_EQ(img.at(static_cast<int>(250 * k), static_cast<int>(250 * k)), Color::hex(0x121318));
}

/// Checks that the app icon draws the dark tile with round corners.
TEST(Brand, AppIconTile) {
    const Image img = render(Mark::floor, Mode::dark, true);
    EXPECT_EQ(img.at(100, 4), Color::hex(0x121318));
    EXPECT_EQ(img.at(1, 1), Color::hex(0x0E0F13));  // outside the round corner
}

/// Checks the flourish: faint emission shapes from a record center, and nothing for core.
TEST(Brand, Flourish) {
    const Color night = Color::hex(0x0E0F13);
    for (const Mark m : {Mark::floor, Mark::core}) {
        SoftwareSurface s({kSide, kSide});
        Painter& p = s.begin();
        p.fill_rect({0, 0, kSide, kSide}, night);
        // One grid unit is one pixel, with the record center at (0, 100): the first bar is at x 150 to 174.
        draw_flourish(p, m, {0, 100}, 1.0f, Mode::dark, 0.5f);
        s.end();
        const Color c = s.to_image().at(162, 100);
        if (m == Mark::core) {
            EXPECT_EQ(c, night);
        } else {
            EXPECT_NE(c, night);
            EXPECT_GT(c.g, night.g);
            EXPECT_LT(c.g, 0xE6);  // fainter than the full color
        }
    }
    EXPECT_EQ(mark_center(Mark::core, {0, 0, 500, 500}), (Point{250, 250}));
    const Point label = mark_center(Mark::label, {0, 0, 500, 500});
    EXPECT_NEAR(label.x, 190.6f, 0.01f);
    EXPECT_NEAR(label.y, 250.0f, 0.01f);
}

/// Checks that the word mark is as wide as its text and that it gives its name to screen readers.
TEST(Brand, WordMark) {
    Root root(test::floor_dark());
    auto& mark = root.set_content(std::make_unique<WordMark>("DeckCast Label", 26.0f));
    root.layout({600, 200});
    EXPECT_EQ(mark.accessible_name(), "DeckCast Label");
    EXPECT_GT(mark.bounds().width, 100.0f);
    EXPECT_GT(mark.bounds().height, 20.0f);
}

}  // namespace
}  // namespace dc::ui
