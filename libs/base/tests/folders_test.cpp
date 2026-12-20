// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/folders.hpp>

#include <gtest/gtest.h>

namespace {

/// Checks that the folders are absolute and end in the DeckCast folder name, when they are known.
TEST(Folders, AreAbsoluteAndNamed) {
    for (const auto& folder : {dc::user_settings_folder(), dc::user_data_folder(), dc::system_settings_folder()}) {
        if (folder.empty()) {
            continue;
        }
        EXPECT_TRUE(folder.is_absolute()) << folder;
        const auto name = folder.filename().string();
        EXPECT_TRUE(name == "deckcast" || name == "DeckCast") << folder;
    }
}

/// Checks that a variable that is not set gives no value.
TEST(Folders, MissingVariable) {
    EXPECT_FALSE(dc::environment_variable("DC_TEST_VARIABLE_THAT_IS_NOT_SET_4711").has_value());
    EXPECT_TRUE(dc::environment_path("DC_TEST_VARIABLE_THAT_IS_NOT_SET_4711").empty());
}

/// Checks that the home folder is the value of its variable.
TEST(Folders, HomeFolder) {
#if defined(_WIN32)
    EXPECT_EQ(dc::home_folder(), dc::environment_path("USERPROFILE"));
#else
    EXPECT_EQ(dc::home_folder(), dc::environment_path("HOME"));
#endif
}

}  // namespace
