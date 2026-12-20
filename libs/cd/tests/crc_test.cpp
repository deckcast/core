// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using dc::u8;
using dc::usize;

namespace dc::cd {
namespace {

/// Gives the bytes of text.
std::vector<u8> bytes(std::string_view text) {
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

/// A CRC continued from the value of the first part is the same as the CRC of all bytes.
TEST(Crc, ContinuesFromAnEarlierValue) {
    Crc32 first;
    first.update(bytes("The quick"));
    Crc32 rest(first.value());
    rest.update(bytes(" brown fox"));
    Crc32 whole;
    whole.update(bytes("The quick brown fox"));
    EXPECT_EQ(rest.value(), whole.value());
    EXPECT_EQ(crc16_ccitt(bytes(" brown fox"), crc16_ccitt(bytes("The quick"))),
              crc16_ccitt(bytes("The quick brown fox")));
    EXPECT_EQ(crc16_ccitt(bytes("123456789"), 0xFFFF), 0x29B1U);  // CRC-16/CCITT-FALSE.
}

/// The CRC without null samples skips the 16-bit samples that are zero.
TEST(Crc, SkipsZeroSamples) {
    Crc32SkipZero skip;
    skip.update(std::vector<u8>{0, 0, 1, 2, 0, 0, 0, 3});
    Crc32 plain;
    plain.update(std::vector<u8>{1, 2, 0, 3});
    EXPECT_EQ(skip.value(), plain.value());
}

}  // namespace
}  // namespace dc::cd

namespace {

/// Gives the MD5 of a text as hexadecimal digits.
std::string md5_of(std::string_view text) {
    dc::cd::Md5 md5;
    md5.update(std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
    return md5.finish_hex();
}

}  // namespace

/// Checks the MD5 test values of RFC 1321, appendix A.5.
TEST(Md5, Rfc1321Values) {
    EXPECT_EQ(md5_of(""), "d41d8cd98f00b204e9800998ecf8427e");
    EXPECT_EQ(md5_of("a"), "0cc175b9c0f1b6a831c399e269772661");
    EXPECT_EQ(md5_of("abc"), "900150983cd24fb0d6963f7d28e17f72");
    EXPECT_EQ(md5_of("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
    EXPECT_EQ(md5_of("abcdefghijklmnopqrstuvwxyz"), "c3fcd3d76192e4007dfb496cca67e13b");
    EXPECT_EQ(md5_of("12345678901234567890123456789012345678901234567890123456789012345678901234567890"),
              "57edf4a22be3c955ac49da2e2107b67a");
}

/// Checks that a digest in parts of many sizes is the same as a digest in one part.
TEST(Md5, PartsGiveTheSameValue) {
    std::vector<u8> data(1000);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i * 7U + 3U);
    }
    dc::cd::Md5 whole;
    whole.update(data);
    const std::string expected = whole.finish_hex();
    for (const usize part : {1U, 13U, 63U, 64U, 65U, 200U}) {
        dc::cd::Md5 md5;
        for (usize pos = 0; pos < data.size(); pos += part) {
            md5.update(std::span<const u8>(data).subspan(pos, std::min(part, data.size() - pos)));
        }
        EXPECT_EQ(md5.finish_hex(), expected) << part;
    }
}
