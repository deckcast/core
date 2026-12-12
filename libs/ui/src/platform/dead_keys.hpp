// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The accents of dead keys, for the X11 and the Wayland backends. Both use the X key symbols, which xkbcommon
/// also uses.

#include <deckcast/base/types.hpp>

#include <cstdint>

namespace dc::ui::detail {

/// Gives the spacing form of the accent of a dead key symbol, as UTF-8, or nullptr for other symbols. A window shows
/// it as composed text until the next key gives the letter.
inline const char* dead_key_accent(u32 keysym) noexcept {
    switch (keysym) {
        case 0xfe50: return "`";  // dead_grave
        case 0xfe51: return "´";  // dead_acute
        case 0xfe52: return "^";  // dead_circumflex
        case 0xfe53: return "~";  // dead_tilde
        case 0xfe54: return "¯";  // dead_macron
        case 0xfe55: return "˘";  // dead_breve
        case 0xfe56: return "˙";  // dead_abovedot
        case 0xfe57: return "¨";  // dead_diaeresis
        case 0xfe58: return "˚";  // dead_abovering
        case 0xfe59: return "˝";  // dead_doubleacute
        case 0xfe5a: return "ˇ";  // dead_caron
        case 0xfe5b: return "¸";  // dead_cedilla
        case 0xfe5c: return "˛";  // dead_ogonek
        case 0xff20: return "·";  // Multi_key, the Compose key
        default: return nullptr;
    }
}

}  // namespace dc::ui::detail
