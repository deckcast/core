// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/qr_code.hpp>

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace {

using dc::QrCode;

/// Gives the modules as a text of 0 and 1, row by row.
std::string modules_of(const QrCode& code) {
    std::string out;
    for (dc::usize y = 0; y < code.size(); ++y) {
        for (dc::usize x = 0; x < code.size(); ++x) {
            out += code.dark(x, y) ? '1' : '0';
        }
    }
    return out;
}

/// Checks the code of an address, module by module. The program zbar reads this code.
TEST(QrCode, MakesTheCodeOfAnAddress) {
    const auto code = QrCode::make("http://192.168.1.20:8080/tonight");
    ASSERT_TRUE(code.ok());
    EXPECT_EQ(modules_of(code.value()),
              "11111110010001110101001111111"
              "10000010001001111010001000001"
              "10111010110011010010001011101"
              "10111010111000110110101011101"
              "10111010100100011001001011101"
              "10000010101010000010001000001"
              "11111110101010101010101111111"
              "00000000100010101010000000000"
              "10111110010100001111101111100"
              "00111000111101110111001010001"
              "00100011010001111100000110000"
              "01101001100101010001011010010"
              "10101011101010110101110101100"
              "00101001111100011001001010101"
              "10111111011100000000011000100"
              "00010000100010101010010100010"
              "01000111100100000100110000100"
              "10110101101011110111011011101"
              "10101110110101110100001001100"
              "10001101001111011001011010010"
              "10011110010100111100111110111"
              "00000000111110001111100011111"
              "11111110010010010101101011100"
              "10000010101110110010100010010"
              "10111010100110000100111111110"
              "10111010110010101110110100011"
              "10111010110110011011101011010"
              "10000010000011001000110110010"
              "11111110111110010100000001100");
}

/// Checks codes with one block and with many blocks. Two independent libraries give the same modules, and zbar reads
/// the codes.
TEST(QrCode, MakesSmallAndLargeCodes) {
    std::string digits;
    while (digits.size() < QrCode::max_text) {
        digits += "0123456789abcdef";
    }
    const std::pair<dc::usize, const char*> expected[] = {
        {1, "4ff229fe7cc87c4310a66305d9b5181f0ae4a372ff3d4256bc63fece626b0ca7"},
        {60, "26f2c393dfdd3613430333949187039086ab737f2a519d2484760864c34dc414"},
        {110, "5e3e9b9f5a913ce0a522b4793a272788bfc9d9fa6d7a09ea3c71282a6c18d942"},
        {213, "c9a63b224a460eb0607a516ca97a25d08773276bd30f88d4c7377dd27d75b150"}};
    for (const auto& [length, digest] : expected) {
        const auto code = QrCode::make(digits.substr(0, length));
        ASSERT_TRUE(code.ok()) << length;
        EXPECT_EQ(dc::to_hex(dc::sha256(modules_of(code.value()))), digest) << length;
    }
}

/// Checks each length, the size and the limits.
TEST(QrCode, TakesEachLength) {
    dc::usize size = 21;
    for (dc::usize length = 1; length <= QrCode::max_text; ++length) {
        const auto code = QrCode::make(std::string(length, '\xe9'));
        ASSERT_TRUE(code.ok()) << length;
        EXPECT_TRUE(code.value().size() == size || code.value().size() == size + 4) << length;
        size = code.value().size();
        EXPECT_FALSE(code.value().dark(size, 0));
    }
    EXPECT_EQ(size, 57U);
    EXPECT_FALSE(QrCode::make("").ok());
    EXPECT_FALSE(QrCode::make(std::string(QrCode::max_text + 1, 'a')).ok());
}

}  // namespace
