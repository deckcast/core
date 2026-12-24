// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The keys that Windows uses for itself. This file does not need windows.h, so the tests run on every system.

#pragma once

#include <deckcast/base/types.hpp>

namespace dc::ui::detail {

/// The modifier keys that are down when a key goes down.
struct HeldKeys {
    bool alt{false};
    bool ctrl{false};
};

/// Tells if a key of Windows opens a system window or a different program, so that a locked window must stop it.
/// Alt+F4 is not in the list, because the program gets it as a request to close the window.
/// @param key The virtual key code (VK_*).
/// @param held The modifier keys that are down.
[[nodiscard]] constexpr bool is_windows_system_key(u32 key, HeldKeys held) noexcept {
    switch (key) {
        case 0x5B:  // VK_LWIN
        case 0x5C:  // VK_RWIN
        case 0x5F:  // VK_SLEEP
        case 0x2C:  // VK_SNAPSHOT opens the Snipping Tool.
            return true;
        case 0x09:  // VK_TAB: Alt+Tab and Ctrl+Alt+Tab
            return held.alt;
        case 0x1B:  // VK_ESCAPE: Alt+Esc, Ctrl+Esc and Ctrl+Shift+Esc
            return held.alt || held.ctrl;
        default:
            // VK_BROWSER_BACK to VK_BROWSER_HOME, and VK_LAUNCH_MAIL to VK_LAUNCH_APP2, start programs.
            return (key >= 0xA6 && key <= 0xAC) || (key >= 0xB4 && key <= 0xB7);
    }
}

}  // namespace dc::ui::detail
