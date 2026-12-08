// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>

#include <gtest/gtest.h>

#include <string_view>
#include <vector>

namespace dc::cd {
namespace {

/// Gives the bytes of text.
std::vector<std::uint8_t> bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

/// The CRCs give the standard check values for "123456789".
TEST(Crc, CheckValues) {
    Crc32 crc;
    crc.update(bytes("123456789"));
    EXPECT_EQ(crc.value(), 0xCBF43926U);
    EXPECT_EQ(crc16_ccitt(bytes("123456789")), 0x31C3U);  // CRC-16/XMODEM.
    EXPECT_EQ(Crc32{}.value(), 0U);
}

/// A CRC-32 in parts is the same as in one part.
TEST(Crc, PartsGiveTheSameValue) {
    Crc32 whole;
    whole.update(bytes("The quick brown fox"));
    Crc32 parts;
    parts.update(bytes("The quick"));
    parts.update(bytes(" brown fox"));
    EXPECT_EQ(whole.value(), parts.value());
}

/// The CRC without null samples skips the 16-bit samples that are zero.
TEST(Crc, SkipsZeroSamples) {
    Crc32SkipZero skip;
    skip.update(std::vector<std::uint8_t>{0, 0, 1, 2, 0, 0, 0, 3});
    Crc32 plain;
    plain.update(std::vector<std::uint8_t>{1, 2, 0, 3});
    EXPECT_EQ(skip.value(), plain.value());
}

}  // namespace
}  // namespace dc::cd
