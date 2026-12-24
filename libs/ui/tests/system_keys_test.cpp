// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "../src/platform/system_keys.hpp"

#include <gtest/gtest.h>

using namespace dc;
using ui::detail::is_windows_system_key;

/// The keys that open the Start menu, the task switcher, Task Manager or a program do not reach Windows.
TEST(SystemKeys, StopsTheKeysThatLeaveTheProgram) {
    for (const u32 key : {0x5BU, 0x5CU, 0x5FU, 0x2CU, 0xA6U, 0xACU, 0xB4U, 0xB7U}) {
        EXPECT_TRUE(is_windows_system_key(key, {})) << key;
    }
    EXPECT_TRUE(is_windows_system_key(0x09, {.alt = true}));
    EXPECT_TRUE(is_windows_system_key(0x1B, {.alt = true}));
    EXPECT_TRUE(is_windows_system_key(0x1B, {.ctrl = true}));
}

/// The keys of the program and of its text fields still work, and so do the volume and play keys.
TEST(SystemKeys, KeepsTheKeysOfTheProgram) {
    EXPECT_FALSE(is_windows_system_key(0x09, {}));              // Tab
    EXPECT_FALSE(is_windows_system_key(0x09, {.ctrl = true}));  // Ctrl+Tab changes the view.
    EXPECT_FALSE(is_windows_system_key(0x1B, {}));              // Esc
    EXPECT_FALSE(is_windows_system_key(0x73, {.alt = true}));   // Alt+F4 asks for the PIN.
    EXPECT_FALSE(is_windows_system_key('A', {.ctrl = true}));
    for (u32 key = 0xAD; key <= 0xB3; ++key) {
        EXPECT_FALSE(is_windows_system_key(key, {})) << key;
    }
}
