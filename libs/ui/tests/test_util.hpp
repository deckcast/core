// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_ui tests: make events and send them to a Root.

#include <deckcast/ui/root.hpp>

#include <deckcast/base/types.hpp>

namespace dc::ui::test {

/// Makes a pointer event.
inline PointerEvent pointer(PointerType type, Point p, PointerButton button = PointerButton::left, int clicks = 1,
                            u8 mods = mod_none) {
    PointerEvent e;
    e.type = type;
    e.position = p;
    e.button = type == PointerType::move || type == PointerType::leave ? PointerButton::none : button;
    e.clicks = clicks;
    e.modifiers = mods;
    return e;
}

/// Sends a left click (down and up) at a point.
inline void click(Root& root, Point p, int clicks = 1) {
    root.dispatch(pointer(PointerType::down, p, PointerButton::left, clicks));
    root.dispatch(pointer(PointerType::up, p, PointerButton::left, clicks));
}

/// Sends a drag with the left button from one point to another, in one move.
inline void drag(Root& root, Point from, Point to, u8 mods = mod_none) {
    root.dispatch(pointer(PointerType::down, from, PointerButton::left, 1, mods));
    root.dispatch(pointer(PointerType::move, to, PointerButton::none, 1, mods));
    root.dispatch(pointer(PointerType::up, to, PointerButton::left, 1, mods));
}

/// Sends a key press (down only).
inline bool key(Root& root, Key k, u8 mods = mod_none) {
    KeyEvent e;
    e.key = k;
    e.modifiers = mods;
    return root.dispatch(e);
}

/// Gives the dark Floor theme, the default theme of the tests.
inline Theme floor_dark() {
    return Theme::make(Product::floor, Mode::dark);
}

}  // namespace dc::ui::test
