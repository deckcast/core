// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/theme.hpp>

#include <gtest/gtest.h>

namespace dc::ui {
namespace {

/// Checks the dark tokens against the brand palette and the dark widget boards.
TEST(Theme, DarkTokensMatchTheBoards) {
    const Theme t = Theme::make(Product::floor, Mode::dark);
    EXPECT_EQ(t.colors.page, Color::hex(0x0E0F13));
    EXPECT_EQ(t.colors.surface, Color::hex(0x121318));
    EXPECT_EQ(t.colors.control, Color::hex(0x1C1E25));
    EXPECT_EQ(t.colors.line, Color::hex(0x2C2F38));
    EXPECT_EQ(t.colors.line_strong, Color::hex(0x3A3E4A));
    EXPECT_EQ(t.colors.text, Color::hex(0xF4EFE6));
    EXPECT_EQ(t.colors.text_muted, Color::hex(0xA9A59C));
    EXPECT_EQ(t.colors.accent, Color::hex(0x2EE6A6));
    EXPECT_EQ(t.colors.on_accent, Color::hex(0x0E0F13));
}

/// Checks the light tokens against the light widget boards.
TEST(Theme, LightTokensMatchTheBoards) {
    const Theme t = Theme::make(Product::dub, Mode::light);
    EXPECT_EQ(t.colors.page, Color::hex(0xF4EFE6));
    EXPECT_EQ(t.colors.surface, Color::hex(0xFFFFFF));
    EXPECT_EQ(t.colors.control, Color::hex(0xEFE9DE));
    EXPECT_EQ(t.colors.field, Color::hex(0xFBF9F5));
    EXPECT_EQ(t.colors.line, Color::hex(0xE2DACB));
    EXPECT_EQ(t.colors.line_strong, Color::hex(0xC9C0AF));
    EXPECT_EQ(t.colors.text, Color::hex(0x121318));
    EXPECT_EQ(t.colors.text_muted, Color::hex(0x5B5A57));
    EXPECT_EQ(t.colors.accent, Color::hex(0xB9420F));
}

/// Checks the bright and ink colors of every product.
TEST(Theme, ProductColors) {
    EXPECT_EQ(product_color(Product::deckcast, Mode::dark), Color::hex(0xFF5A1F));
    EXPECT_EQ(product_color(Product::air, Mode::dark), Color::hex(0xFF3B5C));
    EXPECT_EQ(product_color(Product::label, Mode::dark), Color::hex(0xFFC21A));
    EXPECT_EQ(product_color(Product::vox, Mode::dark), Color::hex(0xFF5CC8));
    EXPECT_EQ(product_color(Product::dub, Mode::dark), Color::hex(0xFF7A45));
    EXPECT_EQ(product_color(Product::dub, Mode::light), Color::hex(0xB9420F));
    EXPECT_EQ(product_color(Product::deckcast, Mode::light), Color::hex(0xC23A0A));
    EXPECT_EQ(product_color(Product::air, Mode::light), Color::hex(0xD11F45));
    EXPECT_EQ(product_color(Product::floor, Mode::light), Color::hex(0x0B7A57));
    EXPECT_EQ(product_color(Product::label, Mode::light), Color::hex(0x8A5E00));
    EXPECT_EQ(product_color(Product::vox, Mode::light), Color::hex(0xB01E86));
    EXPECT_EQ(product_color(Product::roll, Mode::dark), Color::hex(0x1FC7D4));
    EXPECT_EQ(product_color(Product::roll, Mode::light), Color::hex(0x08717A));
    EXPECT_STREQ(to_string(Product::floor), "Floor");
    EXPECT_STREQ(to_string(Product::roll), "Roll");
}

/// Checks that the meter colors stay bright in light mode.
TEST(Theme, MeterColorsAreTheSameInBothModes) {
    const Theme d = Theme::make(Product::air, Mode::dark);
    const Theme l = Theme::make(Product::air, Mode::light);
    EXPECT_EQ(d.colors.meter_low, l.colors.meter_low);
    EXPECT_EQ(d.colors.meter_mid, l.colors.meter_mid);
    EXPECT_EQ(d.colors.meter_high, l.colors.meter_high);
}

}  // namespace
}  // namespace dc::ui
