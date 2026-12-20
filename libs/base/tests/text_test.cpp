// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/text.hpp>

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

namespace dc::text {
namespace {

/// UTF-16 with a surrogate pair gives one 4-byte code point; a surrogate without its pair gives U+FFFD.
TEST(Text, DecodesUtf16) {
    EXPECT_EQ(utf16_to_utf8(std::u16string_view(u"A\u00E9\u20AC")), "A\xC3\xA9\xE2\x82\xAC");
    const std::u16string pair = {0xD83D, 0xDE00};
    EXPECT_EQ(utf16_to_utf8(pair), "\xF0\x9F\x98\x80");
    const std::u16string lone = {0xD83D, u'x', 0xDE00};
    EXPECT_EQ(utf16_to_utf8(lone), "\xEF\xBF\xBDx\xEF\xBF\xBD");
    EXPECT_EQ(utf16_to_utf8(lone.size(), [&lone](usize k) { return u32{lone[k]}; }, u32{'?'}), "?x?");
}

/// The byte forms read both byte orders and can stop at the first zero unit.
TEST(Text, DecodesUtf16Bytes) {
    const std::array<u8, 6> be{0x00, 'H', 0x00, 'i', 0x00, 0x00};
    const std::array<u8, 6> le{'H', 0x00, 'i', 0x00, 0x00, 0x00};
    EXPECT_EQ(utf16_bytes_to_utf8(be, true, true), "Hi");
    EXPECT_EQ(utf16_bytes_to_utf8(le, false, true), "Hi");
    EXPECT_EQ(utf16_bytes_to_utf8(le, false).size(), 3U);
}

/// UTF-8 to UTF-16 and back gives the same text; a bad byte gives U+FFFD.
TEST(Text, EncodesUtf16) {
    const std::string text = "A\xC3\xA9\xF0\x9F\x98\x80";
    const std::u16string units = utf8_to_utf16(text);
    ASSERT_EQ(units.size(), 4U);
    EXPECT_EQ(units[2], 0xD83D);
    EXPECT_EQ(utf16_to_utf8(units), text);
    const auto le = utf8_to_utf16le(text);
    ASSERT_EQ(le.size(), 8U);
    EXPECT_EQ(endian::le16(&le[4]), 0xD83D);
    EXPECT_EQ(utf8_to_utf16("\xFF"), std::u16string(1, char16_t{0xFFFD}));
}

/// The ASCII helpers change only ASCII letters.
TEST(Text, FoldsAsciiCase) {
    EXPECT_EQ(ascii_lower("ReadMe.TXT \xC3\x89"), "readme.txt \xC3\x89");
    EXPECT_EQ(ascii_upper("ReadMe.txt"), "README.TXT");
    EXPECT_TRUE(same_name_ascii("GAME.prg", "game.PRG"));
    EXPECT_FALSE(same_name_ascii("GAME.prg", "game.PR"));
    EXPECT_FALSE(same_name_ascii("[", "{"));
}

/// trim() removes spaces, tabs and line ends at the two ends, or the characters that the caller gives.
TEST(Text, Trims) {
    EXPECT_EQ(trim("  a b \t\r\n"), "a b");
    EXPECT_EQ(trim(" \t\r\n"), "");
    EXPECT_EQ(trim(""), "");
    EXPECT_EQ(trim(" a\r\n", " \t"), "a\r\n");
    EXPECT_EQ(trim(std::string_view("\0ab\0", 4), std::string_view("\0", 1)), "ab");
}

}  // namespace
}  // namespace dc::text
