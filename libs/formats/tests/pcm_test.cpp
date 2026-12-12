// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/pcm.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using dc::f32;
using dc::s32;

namespace {

using dc::formats::float_to_int;
using dc::formats::int_to_float;

/// Checks the full-scale values of each bit depth.
TEST(Pcm, FullScale) {
    EXPECT_FLOAT_EQ(int_to_float(-32768, 16), -1.0F);
    EXPECT_FLOAT_EQ(int_to_float(16384, 16), 0.5F);
    EXPECT_FLOAT_EQ(int_to_float(-8388608, 24), -1.0F);
    EXPECT_FLOAT_EQ(int_to_float(-128, 8), -1.0F);
    EXPECT_EQ(float_to_int(1.0F, 16), 32767);
    EXPECT_EQ(float_to_int(-1.0F, 16), -32768);
    EXPECT_EQ(float_to_int(1.0F, 32), std::numeric_limits<s32>::max());
}

/// Checks that each 16-bit value survives a conversion to float and back.
TEST(Pcm, Int16RoundTripIsExact) {
    for (int v = -32768; v <= 32767; ++v) {
        ASSERT_EQ(float_to_int(int_to_float(v, 16), 16), v);
    }
}

/// Checks that 24-bit values survive a conversion to float and back.
TEST(Pcm, Int24RoundTripIsExact) {
    for (int v = -8388608; v <= 8388607; v += 997) {
        ASSERT_EQ(float_to_int(int_to_float(v, 24), 24), v);
    }
    EXPECT_EQ(float_to_int(int_to_float(8388607, 24), 24), 8388607);
}

/// Checks that values out of range are clamped and that NaN gives 0.
TEST(Pcm, ClampsAndNan) {
    EXPECT_EQ(float_to_int(2.0F, 16), 32767);
    EXPECT_EQ(float_to_int(-2.0F, 24), -8388608);
    EXPECT_EQ(float_to_int(std::numeric_limits<f32>::quiet_NaN(), 16), 0);
}

}  // namespace
