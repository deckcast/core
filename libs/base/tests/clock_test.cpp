// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/clock.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <thread>

using dc::s64;

namespace {

/// Checks that the clock does not go back and that it measures a short sleep.
TEST(Clock, IsMonotonic) {
    const s64 a = dc::monotonic_ns();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const s64 b = dc::monotonic_ns();
    EXPECT_GE(b - a, 1'000'000);
}

}  // namespace
