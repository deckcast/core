// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"

#include <deckcast/cd/subchannel.hpp>

#include <gtest/gtest.h>

#include <array>

namespace dc::cd {
namespace {

/// Makes 12 bytes of Q from the control/ADR byte and 9 data bytes, with a correct CRC.
std::array<std::uint8_t, 12> make_q(std::uint8_t control_adr, std::array<std::uint8_t, 9> data) {
    std::vector<std::uint8_t> q{control_adr};
    q.insert(q.end(), data.begin(), data.end());
    test::put_crc(q);
    std::array<std::uint8_t, 12> out{};
    std::copy(q.begin(), q.end(), out.begin());
    return out;
}

/// Packs 4-bit and 6-bit values into the 72 data bits, most significant bit first.
std::array<std::uint8_t, 9> pack_bits(const std::vector<std::pair<unsigned, unsigned>>& fields) {
    std::array<std::uint8_t, 9> out{};
    unsigned bit = 0;
    for (const auto& [value, width] : fields) {
        for (unsigned i = 0; i < width; ++i, ++bit) {
            if (((value >> (width - 1 - i)) & 1U) != 0) {
                out[bit / 8] = static_cast<std::uint8_t>(out[bit / 8] | (0x80U >> (bit % 8)));
            }
        }
    }
    return out;
}

/// A position frame gives the track, index and times.
TEST(Subchannel, DecodesPosition) {
    // Track 2, index 1, relative 00:01:05, absolute 03:22:10.
    const auto q = make_q(0x01, {0x02, 0x01, 0x00, 0x01, 0x05, 0x00, 0x03, 0x22, 0x10});
    const auto decoded = decode_q(q);
    EXPECT_TRUE(decoded.crc_ok);
    EXPECT_EQ(decoded.kind, QKind::position);
    EXPECT_EQ(decoded.control, 0);
    EXPECT_EQ(decoded.track, 2);
    EXPECT_EQ(decoded.index, 1);
    EXPECT_EQ(decoded.relative, 80);
    EXPECT_EQ(decoded.absolute, (3 * 60 + 22) * 75 + 10 - 150);
}

/// The pregap is index 0; the control bits come from the high nibble.
TEST(Subchannel, DecodesPregapAndControl) {
    const auto q = make_q(0x11, {0x05, 0x00, 0x00, 0x01, 0x74, 0x00, 0x10, 0x00, 0x00});
    const auto decoded = decode_q(q);
    EXPECT_EQ(decoded.control, 1);
    EXPECT_EQ(decoded.track, 5);
    EXPECT_EQ(decoded.index, 0);
    EXPECT_EQ(decoded.relative, 149);
}

/// A catalogue frame gives 13 digits.
TEST(Subchannel, DecodesCatalog) {
    std::vector<std::pair<unsigned, unsigned>> fields;
    for (const char c : std::string("5012345678900")) {
        fields.emplace_back(static_cast<unsigned>(c - '0'), 4);
    }
    const auto decoded = decode_q(make_q(0x02, pack_bits(fields)));
    EXPECT_EQ(decoded.kind, QKind::catalog);
    EXPECT_EQ(decoded.catalog, "5012345678900");
}

/// An ISRC frame gives five letters or digits and seven digits.
TEST(Subchannel, DecodesIsrc) {
    std::vector<std::pair<unsigned, unsigned>> fields;
    for (const char c : std::string("GBAY9")) {
        fields.emplace_back(c >= 'A' ? static_cast<unsigned>(c - 'A' + 17) : static_cast<unsigned>(c - '0'), 6);
    }
    fields.emplace_back(0, 2);
    for (const char c : std::string("2000700")) {
        fields.emplace_back(static_cast<unsigned>(c - '0'), 4);
    }
    const auto decoded = decode_q(make_q(0x03, pack_bits(fields)));
    EXPECT_EQ(decoded.kind, QKind::isrc);
    EXPECT_EQ(decoded.isrc, "GBAY92000700");
}

/// A bad CRC or bad BCD gives no fields.
TEST(Subchannel, RefusesBadData) {
    auto q = make_q(0x01, {0x02, 0x01, 0x00, 0x01, 0x05, 0x00, 0x03, 0x22, 0x10});
    q[3] ^= 0x01;
    const auto bad_crc = decode_q(q);
    EXPECT_FALSE(bad_crc.crc_ok);
    EXPECT_EQ(bad_crc.track, 0);
    const auto bad_bcd = decode_q(make_q(0x01, {0x0A, 0x01, 0, 0, 0, 0, 0, 0, 0}));
    EXPECT_TRUE(bad_bcd.crc_ok);
    EXPECT_EQ(bad_bcd.track, 0);
}

/// The Q bits are bit 6 of each of the 96 raw bytes.
TEST(Subchannel, ExtractsQFromRaw) {
    const auto q = make_q(0x01, {0x07, 0x01, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00});
    std::array<std::uint8_t, 96> raw{};
    for (std::size_t i = 0; i < 96; ++i) {
        raw[i] = 0x80;  // P bit, to check that it is ignored.
        if (((unsigned{q[i / 8]} >> (7U - i % 8U)) & 1U) != 0) {
            raw[i] = static_cast<std::uint8_t>(raw[i] | 0x40U);
        }
    }
    EXPECT_EQ(q_from_raw(raw), q);
    EXPECT_EQ(decode_q(q_from_raw(raw)).track, 7);
}

}  // namespace
}  // namespace dc::cd
