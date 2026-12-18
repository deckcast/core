// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/emu_bank.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "emu_bank_writer.hpp"

namespace dc::formats {
namespace {

/// Makes a channel of n samples that starts at seed.
std::vector<s16> wave(usize n, int seed) {
    std::vector<s16> out(n);
    for (usize i = 0; i < n; ++i) {
        out[i] = static_cast<s16>(((static_cast<int>(i) * 977 + seed * 131) % 60000) - 30000);
    }
    return out;
}

/// Makes a bank with two presets, a stereo sample with a loop and a mono sample.
std::vector<u8> make_bank() {
    test::TestSample stereo{"Flute C4", wave(1000, 1), wave(1000, 2), 44100, true, 200, 899};
    test::TestSample mono{"Click", wave(37, 3), {}, 22050, false, 0, 0};
    return test::build_emu_bank({"Flute", "Flute Soft"}, {stereo, mono});
}

/// Reads the TOC: the types, the numbers and the names.
TEST(EmuBank, ReadsTheToc) {
    const auto bytes = make_bank();
    const auto bank = read_emu_bank(bytes);
    ASSERT_TRUE(bank.ok()) << bank.error().message;
    EXPECT_EQ(bank.value().form_size, bytes.size());
    ASSERT_EQ(bank.value().items.size(), 4U);
    EXPECT_EQ(bank.value().items[0].type, "E4P1");
    EXPECT_EQ(bank.value().items[1].name, "Flute Soft");
    EXPECT_EQ(bank.value().items[2].type, "E3S1");
    EXPECT_EQ(bank.value().items[2].number, 1U);
    EXPECT_EQ(bank.value().items[3].name, "Click");
}

/// Reads the TOC from the start of a file only, but not the samples.
TEST(EmuBank, ReadsTheTocOfAPart) {
    const auto bytes = make_bank();
    const std::vector<u8> head(bytes.begin(), bytes.begin() + 200);
    const auto bank = read_emu_bank(head);
    ASSERT_TRUE(bank.ok()) << bank.error().message;
    ASSERT_EQ(bank.value().items.size(), 4U);
    EXPECT_FALSE(emu_sample_info(head, bank.value().items[2]).ok());
}

/// Gives the facts of a stereo and a mono sample, and decodes them.
TEST(EmuBank, DecodesSamples) {
    const auto bytes = make_bank();
    const auto bank = read_emu_bank(bytes).value();
    const auto info = emu_sample_info(bytes, bank.items[2]);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().channels, 2);
    EXPECT_EQ(info.value().frames, 1000U);
    EXPECT_EQ(info.value().sample_rate, 44100U);
    EXPECT_TRUE(info.value().loop);
    EXPECT_EQ(info.value().loop_start, 200U);
    EXPECT_EQ(info.value().loop_end, 899U);
    const auto audio = decode_emu_sample(bytes, bank.items[2]);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    ASSERT_EQ(audio.value().frames(), 1000U);
    const auto left = wave(1000, 1);
    const auto right = wave(1000, 2);
    for (usize i = 0; i < 1000; ++i) {
        ASSERT_EQ(float_to_int(audio.value().samples[2 * i], 16), left[i]) << i;
        ASSERT_EQ(float_to_int(audio.value().samples[2 * i + 1], 16), right[i]) << i;
    }
    const auto mono = decode_emu_sample(bytes, bank.items[3]);
    ASSERT_TRUE(mono.ok()) << mono.error().message;
    EXPECT_EQ(mono.value().channels, 1);
    EXPECT_EQ(mono.value().sample_rate, 22050U);
    EXPECT_EQ(mono.value().frames(), 37U);
    EXPECT_FALSE(emu_sample_info(bytes, bank.items[3]).value().loop);
    EXPECT_FALSE(decode_emu_sample(bytes, bank.items[0]).ok());
}

/// Lists and decodes the samples of a bank through the SampleBank interface: the presets are not samples.
TEST(EmuBank, OpensAsASampleBank) {
    auto opened = open_emu_sample_bank(make_bank());
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    const SampleBank& bank = opened.value();
    EXPECT_EQ(bank.format_name(), "E-mu E4 bank");
    ASSERT_EQ(bank.samples().size(), 2U);
    EXPECT_EQ(bank.samples()[0].info.channels, 2);
    EXPECT_EQ(bank.samples()[0].info.loop_end, 899U);
    EXPECT_EQ(bank.samples()[1].info.frames, 37U);
    auto mono = bank.decode(1);
    ASSERT_TRUE(mono.ok()) << mono.error().message;
    EXPECT_EQ(mono.value().sample_rate, 22050U);
    EXPECT_FALSE(bank.decode(2).ok());
    EXPECT_FALSE(open_emu_sample_bank({1, 2, 3}).ok());
}

/// Refuses a file that is not a bank, a damaged TOC and a sample with bad offsets.
TEST(EmuBank, RefusesDamagedBanks) {
    auto bytes = make_bank();
    std::vector<u8> riff(bytes);
    std::copy_n("RIFF", 4, riff.begin());
    EXPECT_FALSE(read_emu_bank(riff).ok());
    std::vector<u8> far(bytes);
    test::put_be32(far, 20 + 8, 0x7FFFFFF0U);
    EXPECT_FALSE(read_emu_bank(far).ok());
    std::vector<u8> wrong(bytes);
    const auto bank = read_emu_bank(bytes).value();
    test::put_le32(wrong, static_cast<usize>(bank.items[2].offset) + 8 + 30, 0xFFFFU);
    EXPECT_FALSE(emu_sample_info(wrong, bank.items[2]).ok());
}

/// Reads an Emulator X bank: the presets, the sample links with their UTF-16 names, and the kinds of the items.
TEST(EmuBank, ReadsAnEmulatorXBank) {
    const auto bytes = test::build_emux_bank({"Stereo Piano", "Hall Strings"}, {{1, "Piano C4"}, {44, "Strings A3"}});
    const auto bank = read_emu_bank(bytes);
    ASSERT_TRUE(bank.ok()) << bank.error().message;
    EXPECT_TRUE(bank.value().emulator_x);
    ASSERT_EQ(bank.value().items.size(), 4U);
    EXPECT_EQ(bank.value().items[0].type, "E5P1");
    EXPECT_EQ(bank.value().items[1].name, "Hall Strings");
    EXPECT_EQ(emu_item_kind(bank.value().items[1].type), EmuItemKind::preset);
    EXPECT_EQ(bank.value().items[3].type, "E5SL");
    EXPECT_EQ(bank.value().items[3].number, 44U);
    EXPECT_EQ(bank.value().items[3].name, "Strings A3");
    EXPECT_EQ(bank.value().items[3].size, 6U);
    EXPECT_EQ(emu_item_kind(bank.value().items[3].type), EmuItemKind::sample_link);
    EXPECT_EQ(emu_item_kind("E3S1"), EmuItemKind::sample);
    EXPECT_EQ(emu_item_kind("E4Ma"), EmuItemKind::other);
    EXPECT_FALSE(read_emu_bank(make_bank()).value().emulator_x);
}

/// Decodes a stereo Emulator X sample with a loop and a mono one, and refuses a bad channel byte.
TEST(EmuBank, DecodesEmulatorXSamples) {
    const test::TestSample stereo{"Pad C3", wave(500, 4), wave(500, 5), 32000, true, 100, 449};
    const auto file = test::build_emux_sample(1, stereo);
    const auto bank = read_emu_bank(file);
    ASSERT_TRUE(bank.ok()) << bank.error().message;
    ASSERT_EQ(bank.value().items.size(), 1U);
    const auto& item = bank.value().items[0];
    EXPECT_EQ(item.type, "E5S1");
    EXPECT_EQ(item.name, "Pad C3");
    const auto info = emu_sample_info(file, item);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().channels, 2);
    EXPECT_EQ(info.value().frames, 500U);
    EXPECT_EQ(info.value().sample_rate, 32000U);
    EXPECT_TRUE(info.value().loop);
    EXPECT_EQ(info.value().loop_start, 100U);
    EXPECT_EQ(info.value().loop_end, 449U);
    const auto audio = decode_emu_sample(file, item);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    const auto left = wave(500, 4);
    const auto right = wave(500, 5);
    for (usize i = 0; i < 500; ++i) {
        ASSERT_EQ(float_to_int(audio.value().samples[2 * i], 16), left[i]) << i;
        ASSERT_EQ(float_to_int(audio.value().samples[2 * i + 1], 16), right[i]) << i;
    }

    const test::TestSample mono{"Kick", wave(80, 6), {}, 18000, false, 0, 0};
    const auto mono_file = test::build_emux_sample(2, mono);
    const auto mono_item = read_emu_bank(mono_file).value().items[0];
    const auto mono_audio = decode_emu_sample(mono_file, mono_item);
    ASSERT_TRUE(mono_audio.ok()) << mono_audio.error().message;
    EXPECT_EQ(mono_audio.value().channels, 1);
    EXPECT_EQ(mono_audio.value().frames(), 80U);
    EXPECT_FALSE(emu_sample_info(mono_file, mono_item).value().loop);

    auto bad = mono_file;
    bad[static_cast<usize>(mono_item.offset) + 8 + 116] = 2;
    EXPECT_FALSE(emu_sample_info(bad, mono_item).ok());
    auto short_toc = mono_file;
    test::put_be32(short_toc, 20 + 4, 10);
    EXPECT_FALSE(read_emu_bank(short_toc).ok());
}

}  // namespace
}  // namespace dc::formats
