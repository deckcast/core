// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "text_codec.hpp"
#include "checksum.hpp"
#include "le_bytes.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::detail {
namespace {

/// Gives the bytes of text.
std::vector<u8> bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

/// UTF-16 with a surrogate pair gives one 4-byte code point; a surrogate without its pair gives U+FFFD.
TEST(TextCodec, DecodesUtf16) {
    EXPECT_EQ(utf16_to_utf8(std::u16string_view(u"A\u00E9\u20AC")), "A\xC3\xA9\xE2\x82\xAC");
    const std::u16string pair = {0xD83D, 0xDE00};
    EXPECT_EQ(utf16_to_utf8(pair), "\xF0\x9F\x98\x80");
    const std::u16string lone = {0xD83D, u'x', 0xDE00};
    EXPECT_EQ(utf16_to_utf8(lone), "\xEF\xBF\xBDx\xEF\xBF\xBD");
    EXPECT_EQ(utf16_to_utf8(lone.size(), [&lone](usize k) { return u32{lone[k]}; }, u32{'?'}), "?x?");
}

/// The byte forms read both byte orders and can stop at the first zero unit.
TEST(TextCodec, DecodesUtf16Bytes) {
    const std::array<u8, 6> be{0x00, 'H', 0x00, 'i', 0x00, 0x00};
    const std::array<u8, 6> le{'H', 0x00, 'i', 0x00, 0x00, 0x00};
    EXPECT_EQ(utf16_bytes_to_utf8(be, true, true), "Hi");
    EXPECT_EQ(utf16_bytes_to_utf8(le, false, true), "Hi");
    EXPECT_EQ(utf16_bytes_to_utf8(le, false).size(), 3U);
}

/// UTF-8 to UTF-16 and back gives the same text; a bad byte gives U+FFFD.
TEST(TextCodec, EncodesUtf16) {
    const std::string text = "A\xC3\xA9\xF0\x9F\x98\x80";
    const std::u16string units = utf8_to_utf16(text);
    ASSERT_EQ(units.size(), 4U);
    EXPECT_EQ(units[2], 0xD83D);
    EXPECT_EQ(utf16_to_utf8(units), text);
    const auto le = utf8_to_utf16le(text);
    ASSERT_EQ(le.size(), 8U);
    EXPECT_EQ(le16(&le[4]), 0xD83D);
    EXPECT_EQ(utf8_to_utf16("\xFF"), std::u16string(1, char16_t{0xFFFD}));
}

/// The ASCII helpers change only ASCII letters.
TEST(TextCodec, FoldsAsciiCase) {
    EXPECT_EQ(ascii_lower("ReadMe.TXT \xC3\x89"), "readme.txt \xC3\x89");
    EXPECT_EQ(ascii_upper("ReadMe.txt"), "README.TXT");
    EXPECT_TRUE(same_name_ascii("GAME.prg", "game.PRG"));
    EXPECT_FALSE(same_name_ascii("GAME.prg", "game.PR"));
    EXPECT_FALSE(same_name_ascii("[", "{"));
}

/// The byte-order helpers read and write the same values.
TEST(LeBytes, ReadsWhatItWrites) {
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
