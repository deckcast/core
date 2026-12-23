// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/dvd_audio_channels.hpp>

#include <gtest/gtest.h>

#include <vector>

namespace {

using dc::dvd::Speaker;

/// The table has 21 codes in order, and a lookup finds each code from its speakers.
TEST(DvdAudioChannels, AssignmentTable) {
    const auto& table = dc::dvd::channel_assignments();
    ASSERT_EQ(table.size(), 21U);
    for (dc::usize i = 0; i < table.size(); ++i) {
        EXPECT_EQ(table[i].code, i);
        EXPECT_EQ(dc::dvd::find_channel_assignment(table[i].group1, table[i].group2), table[i].code);
    }
    const auto five_one = dc::dvd::channel_assignment(17);
    ASSERT_TRUE(five_one);
    EXPECT_EQ(five_one->group1, (std::vector<Speaker>{Speaker::left, Speaker::right, Speaker::centre}));
    EXPECT_EQ(five_one->group2, (std::vector<Speaker>{Speaker::lfe, Speaker::left_surround, Speaker::right_surround}));
    EXPECT_FALSE(dc::dvd::channel_assignment(21));
    const std::vector<Speaker> odd{Speaker::centre, Speaker::left};
    EXPECT_FALSE(dc::dvd::find_channel_assignment(odd, {}));
    EXPECT_STREQ(dc::dvd::speaker_name(Speaker::right_surround), "Rs");
}

/// The group rules: the same rate or half of 96 kHz, no group 2 at 192 kHz, fewer bits in group 2, and 9.6 Mbit/s.
TEST(DvdAudioChannels, GroupRules) {
    const auto five_one = *dc::dvd::channel_assignment(17);
    const auto stereo = *dc::dvd::channel_assignment(1);
    // The example of the book: L R C at 96 kHz 24 bits and LFE Ls Rs at 48 kHz 16 bits need 9.216 Mbit/s.
    EXPECT_EQ(dc::dvd::lpcm_bit_rate(five_one, {96'000, 24, 48'000, 16}), 9'216'000U);
    EXPECT_TRUE(dc::dvd::is_valid_channel_groups(five_one, {96'000, 24, 48'000, 16}));
    EXPECT_FALSE(dc::dvd::is_valid_channel_groups(five_one, {96'000, 24, 96'000, 24}));  // 13.8 Mbit/s.
    EXPECT_TRUE(dc::dvd::is_valid_channel_groups(five_one, {48'000, 24, 48'000, 24}));
    EXPECT_FALSE(dc::dvd::is_valid_channel_groups(five_one, {48'000, 16, 48'000, 24}));  // More bits in group 2.
    EXPECT_FALSE(dc::dvd::is_valid_channel_groups(five_one, {48'000, 24, 44'100, 24}));  // Another family.
    EXPECT_FALSE(dc::dvd::is_valid_channel_groups(five_one, {48'000, 24, 24'000, 16}));  // Half of 48 kHz.
    EXPECT_FALSE(dc::dvd::is_valid_channel_groups(*dc::dvd::channel_assignment(2), {192'000, 24, 192'000, 24}));
    EXPECT_TRUE(dc::dvd::is_valid_channel_groups(stereo, {192'000, 24, 0, 0}));
    EXPECT_FALSE(dc::dvd::is_valid_channel_groups(stereo, {32'000, 24, 0, 0}));
}

/// The default table gives the bytes of the example of the book, and inverted channels set phase bits.
TEST(DvdAudioChannels, MixTable) {
    const auto bytes = dc::dvd::encode_mix_table(dc::dvd::default_mix_table());
    const std::array<dc::u8, 18> want{0x00, 0x00, 0x1e, 0xff, 0xff, 0x1e, 0x2d, 0x2d, 0x3c,
                                      0xff, 0xff, 0x3c, 0x4b, 0x4b, 0x00, 0x00, 0x00, 0x00};
    EXPECT_EQ(bytes, want);
    auto table = dc::dvd::default_mix_table();
    table[3].left_invert = true;
    table[0].left_db = -100.0;
    table[1].right_db = 3.0;
    const auto changed = dc::dvd::encode_mix_table(table);
    EXPECT_EQ(changed[0] * 256 + changed[1], 1 << 9);
    EXPECT_EQ(changed[2], 254);
    EXPECT_EQ(changed[5], 0);
}

}  // namespace
