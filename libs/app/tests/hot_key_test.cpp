// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/hot_key.hpp>

#include <gtest/gtest.h>

namespace dc::app {
namespace {

/// Checks the forms that a menu can use.
TEST(HotKey, Parse) {
    EXPECT_EQ(parse_hot_key("Ctrl+O"), (HotKey{ui::Key::other, 'o', ui::mod_control}));
    EXPECT_EQ(parse_hot_key("shift+CTRL+s"), (HotKey{ui::Key::other, 's', ui::mod_control | ui::mod_shift}));
    EXPECT_EQ(parse_hot_key("Alt+1"), (HotKey{ui::Key::other, '1', ui::mod_alt}));
    EXPECT_EQ(parse_hot_key("Del"), (HotKey{ui::Key::del, 0, ui::mod_none}));
    EXPECT_EQ(parse_hot_key("Ctrl+Page Up"), (HotKey{ui::Key::page_up, 0, ui::mod_control}));
}

/// Checks that a text that is not a hot key gives no value.
TEST(HotKey, ParseRefusesOtherText) {
    for (const char* text : {"", "+", "Ctrl+", "Ctrl", "Ctrl+Ctrl+A", "Meta+A", "Ctrl+,", "Ctrl+AB", "Ctrl +A"}) {
        EXPECT_FALSE(parse_hot_key(text)) << text;
    }
}

/// Checks that the text of a hot key reads back, and that the order of the modifiers is fixed.
TEST(HotKey, TextRoundTrip) {
    for (const char* text : {"Ctrl+O", "Ctrl+Alt+Shift+9", "Delete", "Shift+F10", "Alt+Left", "Space"}) {
        const auto key = parse_hot_key(text);
        ASSERT_TRUE(key) << text;
        EXPECT_EQ(to_string(*key), text);
    }
    EXPECT_EQ(to_string(*parse_hot_key("shift+ctrl+s")), "Ctrl+Shift+S");
    EXPECT_EQ(to_string(HotKey{}), "");
}

/// Checks that a key event gives the hot key, and that the Command key of macOS does not change it.
TEST(HotKey, FromEvent) {
    ui::KeyEvent e;
    e.character = 's';
    e.modifiers = ui::mod_control | ui::mod_super;
    EXPECT_EQ(hot_key_of(e), parse_hot_key("Ctrl+S"));
    ui::KeyEvent del;
    del.key = ui::Key::del;
    EXPECT_EQ(hot_key_of(del), parse_hot_key("Delete"));
    EXPECT_TRUE(hot_key_of(ui::KeyEvent{}).empty());
}

}  // namespace
}  // namespace dc::app
