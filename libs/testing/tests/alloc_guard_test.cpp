// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/testing/alloc_guard.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

using dc::f32;

namespace {

/// Checks that the guard sees each allocation.
/// The count can be higher than 2: debug builds of the MSVC library also allocate a container proxy.
TEST(AllocGuard, CountsAllocations) {
    const dc::testing::AllocGuard guard;
    auto p = std::make_unique<int>(4);
    std::vector<int> v(16);
    EXPECT_GE(guard.count(), 2U);
}

/// Checks that code without allocations gives a count of zero.
TEST(AllocGuard, ZeroWithoutAllocations) {
    std::vector<f32> buffer(64, 1.0F);
    const dc::testing::AllocGuard guard;
    for (f32& x : buffer) {
        x *= 0.5F;
    }
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
