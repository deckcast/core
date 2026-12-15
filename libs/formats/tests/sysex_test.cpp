// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/sysex.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::formats {
namespace {

/// Makes the parameters of a preset: the name in the first 12, then values that use all 14 bits.
std::vector<u16> make_params(const std::string& name) {
    std::vector<u16> params(128);
    for (usize i = 0; i < params.size(); ++i) {
        params[i] = i < 12 ? static_cast<u16>(i < name.size() ? name[i] : ' ') : static_cast<u16>((i * 977) & 0x3FFF);
    }
    return params;
}

/// Makes a bank of Proteus presets 64 to 64 + count - 1, the way the preset library files hold them.
std::vector<u8> make_bank(usize count) {
    std::vector<u8> bank;
    for (usize i = 0; i < count; ++i) {
        EmuPreset p;
        p.product = 0x04;
        p.params = make_params("Preset " + std::to_string(i));
        const auto m = write_emu_preset(p, static_cast<u32>(64 + i), 0);
        bank.insert(bank.end(), m.begin(), m.end());
    }
    return bank;
}

/// Splits messages with a one-byte and a three-byte manufacturer ID.
TEST(Sysex, SplitsMessages) {
    const std::vector<u8> file = {0xF0, 0x43, 0x10, 0x01, 0xF7, 0xF0, 0x00, 0x20, 0x29, 0x05, 0xF7};
    const auto m = split_sysex(file);
    ASSERT_TRUE(m.ok()) << m.error().message;
    ASSERT_EQ(m.value().size(), 2U);
    EXPECT_EQ(m.value()[0].offset, 0U);
    EXPECT_EQ(m.value()[0].size, 5U);
    EXPECT_EQ(m.value()[0].manufacturer, 0x43U);
    EXPECT_EQ(m.value()[1].offset, 5U);
    EXPECT_EQ(m.value()[1].manufacturer, 0x2029U);
}

/// Refuses a byte outside a message, a status byte in a message and a message with no end.
TEST(Sysex, RefusesBadFiles) {
    EXPECT_FALSE(split_sysex(std::vector<u8>{0x90, 0x40, 0x7F}).ok());
    EXPECT_FALSE(split_sysex(std::vector<u8>{0xF0, 0x18, 0x90, 0xF7}).ok());
    EXPECT_FALSE(split_sysex(std::vector<u8>{0xF0, 0x18, 0x04}).ok());
    const auto empty = split_sysex(std::vector<u8>{});
    ASSERT_TRUE(empty.ok());
    EXPECT_TRUE(empty.value().empty());
}

/// Reads a bank of 64 Proteus presets: the numbers, the names, the parameters and the checksums.
TEST(Sysex, ReadsEmuPresets) {
    const auto bank = make_bank(64);
    EXPECT_EQ(bank.size(), 16960U);
    const auto presets = read_emu_presets(bank);
    ASSERT_TRUE(presets.ok()) << presets.error().message;
    ASSERT_EQ(presets.value().size(), 64U);
    const auto& p = presets.value()[10];
    EXPECT_EQ(p.message, 10U);
    EXPECT_EQ(p.product, 0x04);
    EXPECT_STREQ(emu_product_name(p.product), "Proteus");
    EXPECT_EQ(p.number, 74U);
    EXPECT_EQ(p.name, "Preset 10");
    EXPECT_TRUE(p.checksum_ok);
    EXPECT_EQ(p.params, make_params("Preset 10"));
}

/// Leaves out other messages, and reports a bad checksum.
TEST(Sysex, SkipsOtherMessagesAndChecksChecksums) {
    std::vector<u8> file = {0xF0, 0x43, 0x10, 0x01, 0xF7};
    auto bank = make_bank(2);
    bank[20] ^= 0x01;
    file.insert(file.end(), bank.begin(), bank.end());
    const auto presets = read_emu_presets(file);
    ASSERT_TRUE(presets.ok()) << presets.error().message;
    ASSERT_EQ(presets.value().size(), 2U);
    EXPECT_EQ(presets.value()[0].message, 1U);
    EXPECT_FALSE(presets.value()[0].checksum_ok);
    EXPECT_TRUE(presets.value()[1].checksum_ok);
}

/// Writes one preset with a new number and device ID, and reads it back.
TEST(Sysex, RenumbersAPreset) {
    const auto presets = read_emu_presets(make_bank(3));
    ASSERT_TRUE(presets.ok());
    const auto one = write_emu_preset(presets.value()[2], 300, 5);
    EXPECT_EQ(one.size(), 265U);
    EXPECT_EQ(one[3], 5);
    const auto back = read_emu_presets(one);
    ASSERT_TRUE(back.ok());
    ASSERT_EQ(back.value().size(), 1U);
    EXPECT_EQ(back.value()[0].number, 300U);
    EXPECT_EQ(back.value()[0].device, 5);
    EXPECT_TRUE(back.value()[0].checksum_ok);
    EXPECT_EQ(back.value()[0].params, presets.value()[2].params);
}

}  // namespace
}  // namespace dc::formats
