// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "checksum.hpp"

#include <gtest/gtest.h>

#include <string_view>
#include <vector>

namespace dc::fs::detail {
namespace {

/// Gives the bytes of text.
std::vector<u8> bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

/// The CRCs give the standard check values for "123456789".
TEST(Checksum, CheckValues) {
    EXPECT_EQ(crc32(bytes("123456789")), 0xCBF43926U);
    EXPECT_EQ(crc32(bytes("56789"), crc32(bytes("1234"))), 0xCBF43926U);
    EXPECT_EQ(crc16_ccitt(bytes("123456789")), 0x31C3U);
    EXPECT_EQ(crc16_ccitt(bytes("123456789"), 0xFFFF), 0x29B1U);
    EXPECT_EQ(crc16_arc(bytes("123456789")), 0xBB3DU);
}

}  // namespace
}  // namespace dc::fs::detail
