// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/des.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

/// Gives the bytes of a hexadecimal text.
std::vector<u8> hex(std::string_view text) {
    std::vector<u8> out;
    for (usize i = 0; i + 1 < text.size(); i += 2) {
        out.push_back(static_cast<u8>(std::stoi(std::string(text.substr(i, 2)), nullptr, 16)));
    }
    return out;
}

/// Gives the first 8 bytes of a vector as a DES block.
DesBlock block(const std::vector<u8>& bytes) {
    DesBlock b{};
    std::copy_n(bytes.begin(), 8, b.begin());
    return b;
}

/// The classic DES example and a FIPS 81 vector encrypt and decrypt.
TEST(Des, KnownVectors) {
    const Des des(block(hex("133457799BBCDFF1")));
    const DesBlock cipher = des.encrypt(block(hex("0123456789ABCDEF")));
    EXPECT_EQ(std::vector<u8>(cipher.begin(), cipher.end()), hex("85E813540F0AB405"));
    const DesBlock plain = des.decrypt(cipher);
    EXPECT_EQ(std::vector<u8>(plain.begin(), plain.end()), hex("0123456789ABCDEF"));
    // FIPS 81, appendix B: "Now is t" with key 0123456789ABCDEF.
    const Des fips(block(hex("0123456789ABCDEF")));
    const DesBlock now = fips.encrypt(block(hex("4E6F772069732074")));
    EXPECT_EQ(std::vector<u8>(now.begin(), now.end()), hex("3FA40E8A984D4815"));
}

/// CBC mode agrees with a reference library and decrypts back.
TEST(Des, Cbc) {
    const Des des(block(hex("0123456789ABCDEF")));
    std::vector<u8> data(24);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i);
    }
    DesBlock iv = block(hex("1122334455667788"));
    des.encrypt_cbc(data, iv);
    EXPECT_EQ(data, hex("77cd2f43914b124b9143b3353da06993a48252d1ea06a5e8"));
    EXPECT_EQ(std::vector<u8>(iv.begin(), iv.end()), hex("a48252d1ea06a5e8"));
    DesBlock back = block(hex("1122334455667788"));
    des.decrypt_cbc(data, back);
    for (usize i = 0; i < data.size(); ++i) {
        EXPECT_EQ(data[i], i);
    }
}

/// The retail MAC pads with zero bytes and agrees with a reference calculation.
TEST(Des, RetailMac) {
    const auto key_bytes = hex("0123456789abcdeffedcba9876543210");
    std::array<u8, 16> key{};
    std::copy(key_bytes.begin(), key_bytes.end(), key.begin());
    std::vector<u8> data(20);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i);
    }
    const DesBlock mac = retail_mac(key, data);
    EXPECT_EQ(std::vector<u8>(mac.begin(), mac.end()), hex("b9e2787edcc996af"));
}

}  // namespace
}  // namespace dc::minidisc
