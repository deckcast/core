// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/cpu.hpp>

#include <gtest/gtest.h>

namespace {

/// Checks that the level is a known one and does not change.
TEST(CpuTest, GivesOneLevel) {
    const dc::CpuLevel level = dc::cpu_level();
    EXPECT_GE(level, dc::CpuLevel::base);
    EXPECT_LE(level, dc::CpuLevel::avx512);
    EXPECT_EQ(dc::cpu_level(), level);
}

/// Checks that a program that needs AVX2 finds it.
TEST(CpuTest, FindsTheInstructionsOfTheBuild) {
#if defined(__AVX2__) && defined(__FMA__)
    EXPECT_GE(dc::cpu_level(), dc::CpuLevel::avx2);
#else
    GTEST_SKIP() << "The build does not need AVX2.";
#endif
}

}  // namespace
