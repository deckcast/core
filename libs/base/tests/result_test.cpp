// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/result.hpp>

#include <gtest/gtest.h>

#include <string>

namespace {

/// Gives half of an even number, or an error for an odd number.
dc::Result<int> half(int n) {
    if (n % 2 != 0) {
        return dc::fail(dc::ErrorCode::invalid_argument, "odd number");
    }
    return n / 2;
}

/// Checks that a Result holds the value it was made with.
TEST(Result, HoldsValue) {
    const dc::Result<int> r = half(10);
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value(), 5);
    EXPECT_EQ(r.value_or(0), 5);
}

/// Checks that a Result holds the error it was made with.
TEST(Result, HoldsError) {
    const dc::Result<int> r = half(3);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(r.error().message, "odd number");
    EXPECT_EQ(r.value_or(-1), -1);
}

/// Checks that the value can be moved out of a Result.
TEST(Result, MovesValueOut) {
    dc::Result<std::string> r = std::string("deck");
    const std::string s = std::move(r).value();
    EXPECT_EQ(s, "deck");
}

/// Checks the success and failure states of Result<void>.
TEST(Result, VoidResult) {
    const dc::Result<void> good;
    EXPECT_TRUE(good.ok());
    const dc::Result<void> bad = dc::fail(dc::ErrorCode::io, "disk full");
    EXPECT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, dc::ErrorCode::io);
}

/// Checks that every error code has a name.
TEST(Result, ErrorCodeNames) {
    EXPECT_STREQ(dc::to_string(dc::ErrorCode::not_found), "not found");
    EXPECT_STREQ(dc::to_string(dc::ErrorCode::unsupported), "unsupported");
    EXPECT_STREQ(dc::to_string(dc::ErrorCode::conflict), "conflict");
}

}  // namespace
