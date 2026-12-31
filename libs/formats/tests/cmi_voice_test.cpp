// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/cmi_voice.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <tuple>
#include <vector>

namespace dc::formats {
namespace {

/// Gives mono audio of n frames with values that an 8-bit sample holds exactly.
PcmAudio test_audio(usize n) {
    PcmAudio audio;
    audio.sample_rate = kCmiSampleRate;
    audio.channels = 1;
    for (usize i = 0; i < n; ++i) {
        audio.samples.push_back(int_to_float(static_cast<s32>(i * 7 % 256) - 128, 8));
    }
    return audio;
}

/// Gives a loop.
SampleInfo loop_info(u64 start, u64 end) {
    SampleInfo info;
    info.loop = true;
    info.loop_start = start;
    info.loop_end = end;
    return info;
}

/// The reader gives back the values of a full voice, with the rate and the key of the CMI.
TEST(CmiVoice, WritesAVoiceThatTheReaderOpens) {
    const auto audio = test_audio(kCmiVoiceSamples);
    auto file = encode_cmi_voice(audio, {});
    ASSERT_TRUE(file.ok()) << file.error().message;
    ASSERT_EQ(file.value().size(), kCmiVoiceBytes);
    ASSERT_TRUE(is_cmi_voice(file.value()));
    auto voice = open_cmi_voice(file.value(), "ORCH5");
    ASSERT_TRUE(voice.ok()) << voice.error().message;
    const auto& v = voice.value();
    EXPECT_EQ(v.format_name(), "Fairlight CMI voice");
    EXPECT_EQ(v.mode(), 4);
    EXPECT_EQ(v.control_file(), "");
    ASSERT_EQ(v.samples().size(), 1U);
    const auto& s = v.samples()[0];
    EXPECT_EQ(s.name, "ORCH5");
    EXPECT_EQ(s.info.sample_rate, 14080U);
    EXPECT_EQ(s.info.root_key, 45);
    EXPECT_EQ(s.info.frames, 16384U);
    EXPECT_FALSE(s.info.loop);
    EXPECT_EQ(v.decode(0).value().samples, audio.samples);
    EXPECT_FALSE(v.decode(1).ok());
}

/// A short sound gets silence at its end. The loop moves to the nearest limits of segments.
TEST(CmiVoice, FillsAShortVoiceAndRoundsTheLoop) {
    const auto audio = test_audio(1000);
    auto file = encode_cmi_voice(audio, loop_info(200, 900));
    ASSERT_TRUE(file.ok()) << file.error().message;
    EXPECT_EQ(file.value()[0x1332], 2);
    EXPECT_EQ(file.value()[0x1333], 6);
    EXPECT_EQ(file.value()[0x133B], 1);
    auto voice = open_cmi_voice(file.value());
    ASSERT_TRUE(voice.ok());
    const auto& info = voice.value().samples()[0].info;
    EXPECT_TRUE(info.loop);
    EXPECT_EQ(info.loop_start, 256U);
    EXPECT_EQ(info.loop_end, 895U);
    const auto pcm = voice.value().decode(0).value().samples;
    EXPECT_TRUE(std::equal(audio.samples.begin(), audio.samples.end(), pcm.begin()));
    EXPECT_TRUE(std::all_of(pcm.begin() + 1000, pcm.end(), [](f32 v) { return v == 0.0F; }));
    // A loop of less than one segment gives one segment, also at the end of the voice.
    const auto full = test_audio(kCmiVoiceSamples);
    auto small = encode_cmi_voice(full, loop_info(16370, 16383));
    ASSERT_TRUE(small.ok());
    EXPECT_EQ(small.value()[0x1332], 127);
    EXPECT_EQ(small.value()[0x1333], 127);
}

/// A voice of mode 1 gives its 32 segments and a loop inside them. The name of the control file has no spaces.
TEST(CmiVoice, ReadsAVoiceOfMode1) {
    auto file = encode_cmi_voice(test_audio(kCmiVoiceSamples), {});
    ASSERT_TRUE(file.ok());
    auto bytes = file.value();
    bytes[0x83] = 1;
    bytes[0x133B] = 1;
    bytes[0xA0] = 'S';
    bytes[0xA1] = '1';
    auto voice = open_cmi_voice(bytes);
    ASSERT_TRUE(voice.ok());
    EXPECT_EQ(voice.value().mode(), 1);
    EXPECT_EQ(voice.value().control_file(), "S1");
    EXPECT_EQ(voice.value().samples()[0].info.frames, 4096U);
    EXPECT_EQ(voice.value().samples()[0].info.loop_end, 4095U);
    EXPECT_EQ(voice.value().decode(0).value().frames(), 4096U);
}

/// Another size, another mode and a damaged loop: the file is refused, or the loop is left off.
TEST(CmiVoice, ChecksTheFile) {
    auto file = encode_cmi_voice(test_audio(256), {});
    ASSERT_TRUE(file.ok());
    auto bytes = file.value();
    EXPECT_FALSE(open_cmi_voice(std::span(bytes).first(21000)).ok());
    for (const auto& [first, last, on] :
         {std::tuple{u8{9}, u8{3}, u8{1}}, {u8{0}, u8{200}, u8{1}}, {u8{0}, u8{9}, u8{7}}}) {
        bytes[0x1332] = first;
        bytes[0x1333] = last;
        bytes[0x133B] = on;
        auto voice = open_cmi_voice(bytes);
        ASSERT_TRUE(voice.ok());
        EXPECT_FALSE(voice.value().samples()[0].info.loop);
    }
    bytes[0x83] = 0x80;
    EXPECT_FALSE(is_cmi_voice(bytes));
}

/// Audio that is too long, stereo or empty is refused.
TEST(CmiVoice, RefusesAudioThatDoesNotFit) {
    EXPECT_FALSE(encode_cmi_voice(test_audio(kCmiVoiceSamples + 1), {}).ok());
    EXPECT_FALSE(encode_cmi_voice(PcmAudio{}, {}).ok());
    auto stereo = test_audio(100);
    stereo.channels = 2;
    EXPECT_FALSE(encode_cmi_voice(stereo, {}).ok());
    EXPECT_FALSE(encode_cmi_voice(test_audio(100), loop_info(50, 100)).ok());
}

}  // namespace
}  // namespace dc::formats
