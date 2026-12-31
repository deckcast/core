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

/// Gives mono audio of n frames with values that a 12-bit sample holds exactly.
PcmAudio test_audio(usize n, u32 rate) {
    PcmAudio audio;
    audio.sample_rate = rate;
    audio.channels = 1;
    for (const s32 v : s900_values(n)) {
        audio.samples.push_back(int_to_float(v, 12));
    }
    return audio;
}

/// Gives the bank facts of a test sample. A loop_end of 0 is no loop.
BankSample test_sample(const std::string& name, u8 key, u64 loop_start, u64 loop_end) {
    BankSample s;
    s.name = name;
    s.info.root_key = key;
    s.info.loop = loop_end != 0;
    s.info.loop_start = loop_start;
    s.info.loop_end = loop_end;
    return s;
}

/// The reader gives back the name, the key, the loop and the values of each sample that the writer makes.
TEST(AkaiSample, WritesSamplesThatTheReaderOpens) {
    for (const auto family : {AkaiSampleFamily::s900, AkaiSampleFamily::s1000, AkaiSampleFamily::s3000}) {
        const auto audio = test_audio(200, 40000);
        auto file = encode_akai_sample(audio, test_sample("Bass_1", 48, 100, 149), family);
        ASSERT_TRUE(file.ok()) << file.error().message;
        auto s = open_akai_sample(file.value(), family);
        ASSERT_TRUE(s.ok()) << s.error().message;
        const auto& sample = s.value().samples()[0];
        EXPECT_EQ(sample.name, "BASS-1");
        EXPECT_EQ(sample.info.root_key, 48);
        EXPECT_EQ(sample.info.sample_rate, 40000U);
        EXPECT_EQ(sample.info.frames, 200U);
        EXPECT_TRUE(sample.info.loop);
        EXPECT_EQ(sample.info.loop_start, 100U);
        EXPECT_EQ(sample.info.loop_end, 149U);
        EXPECT_EQ(s.value().decode(0).value().samples, audio.samples);
    }
}

/// An S900 sample gets an even count of samples. A loop at the end of an S1000 sample gets one more sample, which has
/// the value of the start of the loop.
TEST(AkaiSample, AddsASampleWhereTheSamplerNeedsIt) {
    const auto audio = test_audio(101, 22050);
    auto s900 = encode_akai_sample(audio, test_sample("A", 60, 0, 0), AkaiSampleFamily::s900);
    ASSERT_TRUE(s900.ok());
    auto a = open_akai_sample(s900.value(), AkaiSampleFamily::s900);
    ASSERT_TRUE(a.ok());
    EXPECT_FALSE(a.value().samples()[0].info.loop);
    const auto a_pcm = a.value().decode(0).value();
    ASSERT_EQ(a_pcm.frames(), 102U);
    EXPECT_EQ(a_pcm.samples[100], audio.samples[100]);
    EXPECT_EQ(a_pcm.samples[101], 0.0F);
    auto s1000 = encode_akai_sample(audio, test_sample("A", 60, 40, 100), AkaiSampleFamily::s1000);
    ASSERT_TRUE(s1000.ok());
    auto b = open_akai_sample(s1000.value(), AkaiSampleFamily::s1000);
    ASSERT_TRUE(b.ok());
    EXPECT_EQ(b.value().samples()[0].info.loop_start, 40U);
    EXPECT_EQ(b.value().samples()[0].info.loop_end, 100U);
    const auto b_pcm = b.value().decode(0).value();
    ASSERT_EQ(b_pcm.frames(), 102U);
    EXPECT_EQ(b_pcm.samples[101], audio.samples[40]);
}

/// Stereo audio, no audio, a rate that does not fit and a loop outside the audio are refused.
TEST(AkaiSample, RefusesAudioThatIsNotForASampler) {
    const auto family = AkaiSampleFamily::s1000;
    auto audio = test_audio(100, 44100);
    EXPECT_FALSE(encode_akai_sample(audio, test_sample("A", 60, 50, 100), family).ok());
    EXPECT_FALSE(encode_akai_sample(audio, test_sample("A", 60, 60, 50), family).ok());
    EXPECT_FALSE(encode_akai_sample(audio, test_sample("A", 200, 0, 0), family).ok());
    audio.sample_rate = 96000;
    EXPECT_FALSE(encode_akai_sample(audio, test_sample("A", 60, 0, 0), family).ok());
    audio.sample_rate = 44100;
    audio.channels = 2;
    EXPECT_FALSE(encode_akai_sample(audio, test_sample("A", 60, 0, 0), family).ok());
    EXPECT_FALSE(encode_akai_sample(PcmAudio{}, test_sample("A", 60, 0, 0), family).ok());
}

}  // namespace
}  // namespace dc::formats
