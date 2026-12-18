// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "akai_sample_writer.hpp"

#include <deckcast/formats/akai_sample.hpp>

#include <gtest/gtest.h>

#include <vector>

namespace dc::formats {
namespace {

/// Gives n 12-bit values that cover the range, the negative values included.
std::vector<s32> s900_values(usize n) {
    std::vector<s32> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<s32>((i * 37) % 4096) - 2048;
    }
    return v;
}

/// An S900 file gives its name, rate, key and loop, and decodes the 12-bit values as stored.
TEST(AkaiSample, DecodesAnS900Sample) {
    const auto values = s900_values(200);
    auto s = open_akai_sample(test::make_s900_sample("BASS 1", values, 40000, 'L', 180, 50), AkaiSampleFamily::s900);
    ASSERT_TRUE(s.ok());
    const auto& bank = s.value();
    EXPECT_EQ(bank.format_name(), "Akai S900 sample");
    ASSERT_EQ(bank.samples().size(), 1U);
    const auto& info = bank.samples()[0].info;
    EXPECT_EQ(bank.samples()[0].name, "BASS 1");
    EXPECT_EQ(info.sample_rate, 40000U);
    EXPECT_EQ(info.frames, 200U);
    EXPECT_EQ(bank.root_key(), 60);
    EXPECT_TRUE(info.loop);
    EXPECT_EQ(info.loop_start, 130U);
    EXPECT_EQ(info.loop_end, 179U);
    auto audio = bank.decode(0);
    ASSERT_TRUE(audio.ok());
    ASSERT_EQ(audio.value().frames(), 200U);
    for (usize i = 0; i < values.size(); ++i) {
        EXPECT_EQ(float_to_int(audio.value().samples[i], 12), values[i]) << i;
    }
    EXPECT_FALSE(bank.decode(1).ok());
}

/// A one-shot S900 sample has no loop.
TEST(AkaiSample, KeepsAOneShotUnlooped) {
    auto s =
        open_akai_sample(test::make_s900_sample("HIT", s900_values(64), 25000, 'O', 64, 10), AkaiSampleFamily::s900);
    ASSERT_TRUE(s.ok());
    EXPECT_FALSE(s.value().samples()[0].info.loop);
}

/// An S1000 file gives its name from the Akai code, its key and loop, and decodes the 16-bit values as stored.
TEST(AkaiSample, DecodesAnS1000Sample) {
    std::vector<s16> values(300);
    for (usize i = 0; i < values.size(); ++i) {
        values[i] = static_cast<s16>(static_cast<s32>(i * 211) - 32768);
    }
    auto s =
        open_akai_sample(test::make_s1000_sample("PIANO C3", values, 44100, 48, 290, 100), AkaiSampleFamily::s1000);
    ASSERT_TRUE(s.ok());
    const auto& bank = s.value();
    EXPECT_EQ(bank.format_name(), "Akai S1000 sample");
    EXPECT_EQ(bank.samples()[0].name, "PIANO C3");
    EXPECT_EQ(bank.root_key(), 48);
    const auto& info = bank.samples()[0].info;
    EXPECT_EQ(info.sample_rate, 44100U);
    EXPECT_TRUE(info.loop);
    EXPECT_EQ(info.loop_start, 190U);
    EXPECT_EQ(info.loop_end, 289U);
    auto audio = bank.decode(0);
    ASSERT_TRUE(audio.ok());
    ASSERT_EQ(audio.value().frames(), values.size());
    for (usize i = 0; i < values.size(); ++i) {
        EXPECT_EQ(float_to_int(audio.value().samples[i], 16), values[i]) << i;
    }
}

/// An S3000 file has its data after a header of 192 bytes.
TEST(AkaiSample, DecodesAnS3000Sample) {
    std::vector<s16> values(120);
    for (usize i = 0; i < values.size(); ++i) {
        values[i] = static_cast<s16>(static_cast<s32>(i * 500) - 30000);
    }
    auto s = open_akai_sample(test::make_s1000_sample("EL BASS G1", values, 29400, 31, 100, 40, true),
                              AkaiSampleFamily::s3000);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(s.value().format_name(), "Akai S3000 sample");
    EXPECT_EQ(s.value().samples()[0].name, "EL BASS G1");
    EXPECT_EQ(s.value().samples()[0].info.sample_rate, 29400U);
    EXPECT_EQ(s.value().samples()[0].info.loop_start, 60U);
    auto audio = s.value().decode(0);
    ASSERT_TRUE(audio.ok());
    ASSERT_EQ(audio.value().frames(), values.size());
    for (usize i = 0; i < values.size(); ++i) {
        EXPECT_EQ(float_to_int(audio.value().samples[i], 16), values[i]) << i;
    }
}

/// Short files, a bad S1000 mark, and a rate of 0 are refused.
TEST(AkaiSample, RefusesDamagedFiles) {
    EXPECT_FALSE(open_akai_sample(std::vector<u8>(20), AkaiSampleFamily::s900).ok());
    auto s900 = test::make_s900_sample("A", s900_values(100), 25000, 'O', 100, 0);
    s900.resize(s900.size() - 10);
    EXPECT_FALSE(open_akai_sample(s900, AkaiSampleFamily::s900).ok());
    auto s1000 = test::make_s1000_sample("A", std::vector<s16>(10), 44100, 60, 0, 0);
    s1000[0] = 1;
    EXPECT_FALSE(open_akai_sample(s1000, AkaiSampleFamily::s1000).ok());
    auto no_rate = test::make_s1000_sample("A", std::vector<s16>(10), 0, 60, 0, 0);
    EXPECT_FALSE(open_akai_sample(no_rate, AkaiSampleFamily::s1000).ok());
}

}  // namespace
}  // namespace dc::formats
