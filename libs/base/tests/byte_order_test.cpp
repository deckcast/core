// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace dc::endian {
namespace {

/// The byte-order helpers read and write the same values.
TEST(ByteOrder, ReadsWhatItWrites) {
    std::array<u8, 8> b{};
    put_le32(b.data(), 0x12345678U);
    EXPECT_EQ(le32(b.data()), 0x12345678U);
    EXPECT_EQ(le24(b.data()), 0x345678U);
    EXPECT_EQ(get_le(b.data(), 3), 0x345678U);
    put_be64(b.data(), 0x0102030405060708ULL);
    EXPECT_EQ(be64(b.data()), 0x0102030405060708ULL);
    EXPECT_EQ(be24(b.data()), 0x010203U);
    EXPECT_EQ(get_be(b.data(), 2), 0x0102U);
    std::vector<u8> v;
    append_be(v, 0xABCD, 2);
    append_le(v, 0xABCD, 2);
    EXPECT_EQ(v, (std::vector<u8>{0xAB, 0xCD, 0xCD, 0xAB}));
}

/// The forms with a span and an offset read the same values as the forms with a pointer.
TEST(ByteOrder, ReadsAtAnOffsetOfASpan) {
    const std::vector<u8> b{0xFF, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    EXPECT_EQ(le16(b, 1), 0x0201U);
    EXPECT_EQ(be16(b, 1), 0x0102U);
    EXPECT_EQ(le24(b, 1), 0x030201U);
    EXPECT_EQ(be24(b, 1), 0x010203U);
    EXPECT_EQ(le32(b, 1), 0x04030201U);
    EXPECT_EQ(be32(b, 1), 0x01020304U);
    EXPECT_EQ(le64(b, 1), 0x0807060504030201ULL);
    EXPECT_EQ(be64(b, 1), 0x0102030405060708ULL);
    EXPECT_EQ(les32(b.data()), static_cast<s32>(0x03020100U | 0xFFU));
}

}  // namespace
}  // namespace dc::endian
