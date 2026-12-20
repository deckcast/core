// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/cancel.hpp>

#include <gtest/gtest.h>

#include <atomic>

namespace {

/// Checks that a null flag and a clear flag are not set, and that a set flag is.
TEST(Cancel, Flag) {
    EXPECT_FALSE(dc::is_cancelled(nullptr));
    std::atomic<bool> flag{false};
    EXPECT_FALSE(dc::is_cancelled(&flag));
    flag = true;
    EXPECT_TRUE(dc::is_cancelled(&flag));
}

}  // namespace
