// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/denormal.hpp>

#include <gtest/gtest.h>

#include <limits>

namespace {

/// Gives a * b. The volatile values stop the compiler from calculating it at compile time.
float multiply(float a, float b) {
    volatile float x = a;
    volatile float y = b;
    return x * y;
}

/// Checks that denormals become zero in the guard, and not after it.
TEST(DenormalGuard, FlushesInScopeOnly) {
    if (!dc::dsp::DenormalGuard::supported()) {
        GTEST_SKIP() << "This build cannot flush denormals";
    }
    const float tiny = std::numeric_limits<float>::min();  // The smallest normal float.
    EXPECT_GT(multiply(tiny, 0.5F), 0.0F);
    {
        const dc::dsp::DenormalGuard guard;
        EXPECT_EQ(multiply(tiny, 0.5F), 0.0F);
    }
    EXPECT_GT(multiply(tiny, 0.5F), 0.0F);
}

}  // namespace
