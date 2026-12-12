// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>

#include <limits>
#include <type_traits>

#include <gtest/gtest.h>

namespace dc {
namespace {

/// Checks the size and the sign of each short number type.
TEST(Types, SizesAndSigns) {
    static_assert(sizeof(s8) == 1 && sizeof(u8) == 1);
    static_assert(sizeof(s16) == 2 && sizeof(u16) == 2);
    static_assert(sizeof(s32) == 4 && sizeof(u32) == 4);
    static_assert(sizeof(s64) == 8 && sizeof(u64) == 8);
    static_assert(sizeof(usize) == sizeof(void*) && sizeof(ssize) == sizeof(void*));
    static_assert(std::is_signed_v<s8> && std::is_signed_v<s16> && std::is_signed_v<s32> && std::is_signed_v<s64>);
    static_assert(std::is_unsigned_v<u8> && std::is_unsigned_v<u16> && std::is_unsigned_v<u32> &&
                  std::is_unsigned_v<u64> && std::is_unsigned_v<usize>);
    static_assert(std::numeric_limits<f32>::is_iec559 && std::numeric_limits<f64>::is_iec559);
    EXPECT_EQ(std::numeric_limits<u32>::max(), 0xFFFFFFFFU);
}

}  // namespace
}  // namespace dc
