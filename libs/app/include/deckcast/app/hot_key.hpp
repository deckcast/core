// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A key with its modifiers, as the menus show it and as a KeyEvent gives it.

#include <optional>
#include <string>
#include <string_view>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/event.hpp>

namespace dc::app {

/// A hot key, for example Ctrl+Shift+S. It has a letter or digit in character, or a named key in key.
struct HotKey {
    ui::Key key{ui::Key::other};  ///< The named key, or other when character is set.
    char character{0};            ///< The lower-case letter or the digit, or 0 when key is set.
    u8 modifiers{ui::mod_none};   ///< Ctrl, Shift and Alt. On macOS, Ctrl is the Command key.

    /// Tells if there is no key.
    [[nodiscard]] constexpr bool empty() const noexcept { return key == ui::Key::other && character == 0; }

    /// Gives a number that is different for each hot key, for a hash table.
    [[nodiscard]] constexpr u32 code() const noexcept {
        return (static_cast<u32>(key) << 16U) | (static_cast<u32>(static_cast<u8>(character)) << 8U) | modifiers;
    }

    /// Compares the keys.
    friend constexpr bool operator==(const HotKey&, const HotKey&) noexcept = default;
};

/// Reads a hot key such as "Ctrl+Shift+S", "Alt+1" or "Delete". Upper and lower case are the same. Gives no value
/// for a text that is not a hot key.
[[nodiscard]] std::optional<HotKey> parse_hot_key(std::string_view text);

/// Writes a hot key as the menus show it: Ctrl, Alt, Shift, then the key. An empty hot key gives an empty text.
[[nodiscard]] std::string to_string(const HotKey& hot_key);

/// Gives the hot key of a key event. The result is empty for a key that cannot be a hot key.
[[nodiscard]] HotKey hot_key_of(const ui::KeyEvent& event) noexcept;

}  // namespace dc::app
