// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/object/crypto.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::object {
namespace {

/// SHA-256 gives the test values of FIPS 180-4 (the examples of NIST), also when the data arrives in parts.
TEST(Sha256, NistVectors) {
    EXPECT_EQ(to_hex(sha256("")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(to_hex(sha256("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(to_hex(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    const std::string million(1000000, 'a');
    EXPECT_EQ(to_hex(sha256(million)), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    // The same data in parts of different sizes.
    for (const std::size_t part : {1U, 63U, 64U, 65U, 1000U}) {
        Sha256 hash;
        for (std::size_t pos = 0; pos < million.size(); pos += part) {
            hash.update(std::string_view(million).substr(pos, part));
        }
        EXPECT_EQ(to_hex(hash.finish()), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") << part;
    }
}

/// HMAC-SHA-256 gives the test values of RFC 4231, also with a key that is longer than a block.
TEST(Sha256, HmacRfc4231) {
    const std::vector<std::uint8_t> key1(20, 0x0b);
    EXPECT_EQ(to_hex(hmac_sha256(key1, "Hi There")),
              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    EXPECT_EQ(to_hex(hmac_sha256("Jefe", "what do ya want for nothing?")),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    const std::vector<std::uint8_t> key6(131, 0xaa);
    EXPECT_EQ(to_hex(hmac_sha256(key6, "Test Using Larger Than Block-Size Key - Hash Key First")),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

/// Base64 gives the test values of RFC 4648.
TEST(Sha256, Base64Rfc4648) {
    const auto encode = [](std::string_view text) {
        return to_base64({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    };
    EXPECT_EQ(encode(""), "");
    EXPECT_EQ(encode("f"), "Zg==");
    EXPECT_EQ(encode("fo"), "Zm8=");
    EXPECT_EQ(encode("foo"), "Zm9v");
    EXPECT_EQ(encode("foob"), "Zm9vYg==");
    EXPECT_EQ(encode("fooba"), "Zm9vYmE=");
    EXPECT_EQ(encode("foobar"), "Zm9vYmFy");
    EXPECT_EQ(to_base64(sha256("Welcome to Amazon S3.")), "RM591nyVng01JP+sF3Hfu6h9K2tLTpnkIDSouAP4sHI=");
}

}  // namespace
}  // namespace dc::object
