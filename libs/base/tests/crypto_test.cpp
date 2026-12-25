// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace dc {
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
    for (const usize part : {1U, 63U, 64U, 65U, 1000U}) {
        Sha256 hash;
        for (usize pos = 0; pos < million.size(); pos += part) {
            hash.update(std::string_view(million).substr(pos, part));
        }
        EXPECT_EQ(to_hex(hash.finish()), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") << part;
    }
}

/// HMAC-SHA-256 gives the test values of RFC 4231, also with a key that is longer than a block.
TEST(Sha256, HmacRfc4231) {
    const std::vector<u8> key1(20, 0x0b);
    EXPECT_EQ(to_hex(hmac_sha256(key1, "Hi There")),
              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    EXPECT_EQ(to_hex(hmac_sha256("Jefe", "what do ya want for nothing?")),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    const std::vector<u8> key6(131, 0xaa);
    EXPECT_EQ(to_hex(hmac_sha256(key6, "Test Using Larger Than Block-Size Key - Hash Key First")),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

/// Checks PBKDF2 against the values of the Python hashlib module, which uses OpenSSL.
TEST(Sha256, Pbkdf2) {
    EXPECT_EQ(to_hex(pbkdf2_sha256("password", "salt", 1)),
              "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    EXPECT_EQ(to_hex(pbkdf2_sha256("password", "salt", 4096)),
              "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
}

/// Base64 gives the test values of RFC 4648.
TEST(Sha256, Base64Rfc4648) {
    const auto encode = [](std::string_view text) {
        return to_base64({reinterpret_cast<const u8*>(text.data()), text.size()});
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

/// Base64 text reads back to its bytes, and invalid text gives no value.
TEST(Sha256, Base64Read) {
    const auto decode = [](std::string_view text) -> std::optional<std::string> {
        auto bytes = from_base64(text);
        if (!bytes) {
            return std::nullopt;
        }
        return std::string(bytes->begin(), bytes->end());
    };
    EXPECT_EQ(decode(""), "");
    EXPECT_EQ(decode("Zg=="), "f");
    EXPECT_EQ(decode("Zm8="), "fo");
    EXPECT_EQ(decode("Zm9vYmFy"), "foobar");
    std::vector<u8> all(256);
    for (usize i = 0; i < all.size(); ++i) {
        all[i] = static_cast<u8>(i);
    }
    EXPECT_EQ(from_base64(to_base64(all)), all);
    EXPECT_FALSE(decode("Zg="));   // Not a multiple of 4.
    EXPECT_FALSE(decode("Zh=="));  // Bits after the data.
    EXPECT_FALSE(decode("Z==="));  // Too much padding.
    EXPECT_FALSE(decode("Zg==Zg=="));
    EXPECT_FALSE(decode("Zm9-"));
}

/// Gives the same SHA-1 digest in parts of each size as in one part, also for a million "a" bytes.
TEST(Sha1, InParts) {
    std::string text;
    for (int i = 0; i < 1000; ++i) {
        text += static_cast<char>('a' + i % 26);
    }
    const auto whole = sha1(text);
    for (const usize part : {1U, 7U, 55U, 56U, 63U, 64U, 65U, 200U}) {
        Sha1 digest;
        for (usize at = 0; at < text.size(); at += part) {
            digest.update(std::string_view(text).substr(at, part));
        }
        EXPECT_EQ(digest.finish(), whole) << part;
    }
    Sha1 million;
    const std::string block(1000, 'a');
    for (int i = 0; i < 1000; ++i) {
        million.update(block);
    }
    EXPECT_EQ(to_hex(million.finish()), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

/// SHA-1 gives the digests of FIPS 180-2 and the WebSocket accept key of RFC 6455.
TEST(Sha1, KnownVectors) {
    EXPECT_EQ(to_hex(sha1("")), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    EXPECT_EQ(to_hex(sha1("abc")), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(to_hex(sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
              "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    EXPECT_EQ(to_base64(sha1("dGhlIHNhbXBsZSBub25jZQ==258EAFA5-E914-47DA-95CA-C5AB0DC85B11")),
              "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

}  // namespace
}  // namespace dc
