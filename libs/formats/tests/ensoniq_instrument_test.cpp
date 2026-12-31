// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/formats/ensoniq_instrument.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "ensoniq_instrument_writer.hpp"

namespace dc::formats {
namespace {

/// Gives test sample data: a ramp of n values with a step.
std::vector<s16> ramp(usize n, s32 step) {
    std::vector<s16> out(n);
    for (usize i = 0; i < n; ++i) {
        out[i] = static_cast<s16>(static_cast<s32>(i) * step - 16000);
    }
    return out;
}

/// The test instrument: a looped wavesample, a wavesample without data (it uses the data of another one), and a
/// wavesample that starts after sample 0, with loop points but the loop mode 0 (no loop).
std::vector<u8> test_instrument() {
    TestWavesample looped{"PAD C3", ramp(1000, 30), 0, 999, 200, 900, 0x1400};
    TestWavesample copy{"PAD COPY", {}, 0, 999, 200, 900, 0x1400};
    TestWavesample hit{"HIT", ramp(600, -20), 10, 593, 100, 500, 0x0100, 0};
    return make_ensoniq_instrument("TEST INST", {looped, copy, hit});
}

/// The reader finds the wavesamples with data, their facts and their loops.
TEST(EnsoniqInstrument, ReadsTheWavesamples) {
    auto inst = open_ensoniq_instrument(test_instrument());
    ASSERT_TRUE(inst.ok()) << inst.error().message;
    const auto& in = inst.value();
    EXPECT_EQ(in.format_name(), "Ensoniq EPS instrument");
    EXPECT_EQ(in.name(), "TEST INST");
    ASSERT_EQ(in.samples().size(), 2U);
    const auto& a = in.samples()[0];
    EXPECT_EQ(a.number, 1U);
    EXPECT_EQ(a.name, "PAD C3");
    EXPECT_EQ(a.info.sample_rate, 31250U);
    EXPECT_EQ(a.info.frames, 1000U);
    EXPECT_TRUE(a.info.loop);
    EXPECT_EQ(a.info.loop_start, 200U);
    EXPECT_EQ(a.info.loop_end, 900U);
    const auto& b = in.samples()[1];
    EXPECT_EQ(b.name, "HIT");
    EXPECT_EQ(b.info.sample_rate, 44100U);
    EXPECT_EQ(b.info.frames, 584U);
    EXPECT_FALSE(b.info.loop);
    EXPECT_EQ(in.wavesamples()[1].start, 10U);
    EXPECT_EQ(in.wavesamples()[1].root_key, 60U);
    EXPECT_EQ(in.wavesamples()[1].loop_mode, 0U);
    EXPECT_EQ(in.wavesamples()[0].loop_mode, 3U);
}

/// An end one sample past the data (as some factory disks store it) gives the last sample as the end.
TEST(EnsoniqInstrument, AcceptsAnEndOnePastTheData) {
    TestWavesample piano{"PIANO F3", ramp(800, 10), 0, 800, 0, 0, 0x1400, 0};
    auto inst = open_ensoniq_instrument(make_ensoniq_instrument("PIANO", {piano}));
    ASSERT_TRUE(inst.ok()) << inst.error().message;
    ASSERT_EQ(inst.value().samples().size(), 1U);
    EXPECT_EQ(inst.value().samples()[0].info.frames, 800U);
    auto audio = inst.value().decode(0);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().samples.size(), 800U);
}

/// Decoding gives the stored values from the sample start to the sample end.
TEST(EnsoniqInstrument, DecodesTheStoredValues) {
    auto inst = open_ensoniq_instrument(test_instrument());
    ASSERT_TRUE(inst.ok());
    auto audio = inst.value().decode(1);
    ASSERT_TRUE(audio.ok());
    ASSERT_EQ(audio.value().samples.size(), 584U);
    EXPECT_EQ(audio.value().channels, 1U);
    EXPECT_FLOAT_EQ(audio.value().samples[0], int_to_float(10 * -20 - 16000, 16));
    EXPECT_FLOAT_EQ(audio.value().samples[583], int_to_float(593 * -20 - 16000, 16));
    EXPECT_FALSE(inst.value().decode(2).ok());
}

/// The rate word divides 625 kHz; 0100h is 44.1 kHz and a smaller value 48 kHz.
TEST(EnsoniqInstrument, GivesTheSampleRate) {
    EXPECT_EQ(ensoniq_sample_rate(0x1000), 39063U);
    EXPECT_EQ(ensoniq_sample_rate(0x1400), 31250U);
    EXPECT_EQ(ensoniq_sample_rate(0x1680), 27778U);
    EXPECT_EQ(ensoniq_sample_rate(0x0100), 44100U);
    EXPECT_EQ(ensoniq_sample_rate(0x0000), 48000U);
}

/// An EFE file of an instrument opens; an EFE file of another type and other bytes do not.
TEST(EnsoniqInstrument, OpensAnEfeFile) {
    const auto data = test_instrument();
    const auto efe = make_efe(kEnsoniqInstrumentType, "TEST INST", data);
    EXPECT_TRUE(has_efe_header(efe));
    auto file = read_efe(efe);
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(file.value().name, "TEST INST");
    EXPECT_EQ(file.value().blocks, data.size() / 512);
    auto inst = open_efe_instrument(efe);
    ASSERT_TRUE(inst.ok());
    EXPECT_EQ(inst.value().samples().size(), 2U);
    EXPECT_FALSE(open_efe_instrument(make_efe(4, "BANK", std::vector<u8>(512, 0))).ok());
    EXPECT_FALSE(read_efe(data).ok());
    auto cut = efe;
    cut.resize(cut.size() - 512);
    EXPECT_FALSE(read_efe(cut).ok());
}

/// The first part of an instrument that spans two disks opens with allow_first_part and gives the wavesamples inside
/// it. The joined parts give the whole instrument.
TEST(EnsoniqInstrument, OpensTheFirstPartOfASplitInstrument) {
    const auto whole = test_instrument();
    // Cut the file in the middle of the last wavesample ("HIT").
    const std::vector<u8> first(whole.begin(), whole.end() - 400);
    const std::vector<u8> second(whole.end() - 400, whole.end());
    EXPECT_FALSE(open_ensoniq_instrument(first).ok());
    auto part = open_ensoniq_instrument(first, EnsoniqParts::allow_first_part);
    ASSERT_TRUE(part.ok()) << part.error().message;
    EXPECT_FALSE(part.value().complete());
    ASSERT_EQ(part.value().samples().size(), 1U);
    EXPECT_EQ(part.value().samples()[0].name, "PAD C3");
    std::vector<u8> joined = first;
    joined.insert(joined.end(), second.begin(), second.end());
    auto all = open_ensoniq_instrument(joined, EnsoniqParts::allow_first_part);
    ASSERT_TRUE(all.ok());
    EXPECT_TRUE(all.value().complete());
    EXPECT_EQ(all.value().samples().size(), 2U);
}

/// The reader refuses a file whose instrument size or object sizes are outside the file.
TEST(EnsoniqInstrument, RefusesDamagedFiles) {
    EXPECT_FALSE(open_ensoniq_instrument(std::vector<u8>(100, 0)).ok());
    EXPECT_FALSE(open_ensoniq_instrument(std::vector<u8>(4096, 0)).ok());
    auto data = test_instrument();
    put_object_size(data, 0, data.size() / 2 + 8);
    EXPECT_FALSE(open_ensoniq_instrument(data).ok());
    data = test_instrument();
    put_object_size(data, 328, 0);
    EXPECT_FALSE(open_ensoniq_instrument(data).ok());
}

/// Gives a sound of n samples with a ramp from value.
EnsoniqSound test_sound(const std::string& name, usize n, s32 value, u8 low, u8 high) {
    EnsoniqSound s;
    s.audio.sample_rate = 31250;
    s.audio.channels = 1;
    for (usize i = 0; i < n; ++i) {
        s.audio.samples.push_back(int_to_float(value + static_cast<s32>(i), 16));
    }
    s.sample.name = name;
    s.sample.info.root_key = low;
    s.low_key = low;
    s.high_key = high;
    return s;
}

/// The reader gives back the names, the keys, the loop and the values of the sounds of a new instrument.
TEST(EnsoniqInstrument, WritesAnInstrumentThatTheReaderOpens) {
    std::vector<EnsoniqSound> sounds{test_sound("kick", 1003, -500, 36, 47), test_sound("SNARE", 777, 2000, 48, 60)};
    sounds[0].sample.info.loop = true;
    sounds[0].sample.info.loop_start = 100;
    sounds[0].sample.info.loop_end = 899;
    auto file = encode_ensoniq_instrument("My Drums", sounds);
    ASSERT_TRUE(file.ok()) << file.error().message;
    const auto& bytes = file.value();
    EXPECT_EQ(bytes.size() % 512, 0U);
    auto in = open_ensoniq_instrument(bytes);
    ASSERT_TRUE(in.ok()) << in.error().message;
    EXPECT_EQ(in.value().name(), "MY DRUMS");
    const auto samples = in.value().samples();
    ASSERT_EQ(samples.size(), 2U);
    EXPECT_EQ(samples[0].name, "KICK");
    EXPECT_EQ(samples[0].info.sample_rate, 31250U);
    EXPECT_EQ(samples[0].info.frames, 1003U);
    EXPECT_EQ(samples[0].info.root_key, 36);
    EXPECT_TRUE(samples[0].info.loop);
    EXPECT_EQ(samples[0].info.loop_start, 100U);
    EXPECT_EQ(samples[0].info.loop_end, 899U);
    EXPECT_FALSE(samples[1].info.loop);
    EXPECT_EQ(in.value().wavesamples()[1].low_key, 48);
    EXPECT_EQ(in.value().wavesamples()[1].high_key, 60);
    EXPECT_EQ(in.value().decode(0).value().samples, sounds[0].audio.samples);
    // The last sound can have silence after it, to the end of the block.
    auto last = in.value().decode(1).value().samples;
    ASSERT_GE(last.size(), 777U);
    EXPECT_LE(last.size(), 777U + 262U);
    EXPECT_TRUE(std::all_of(last.begin() + 777, last.end(), [](f32 v) { return v == 0.0F; }));
    last.resize(777);
    EXPECT_EQ(last, sounds[1].audio.samples);
}

/// The tables of a new instrument lead to its layer and its wavesamples, and the layer has the number of the
/// wavesample of each key.
TEST(EnsoniqInstrument, WritesThePlacesAndTheKeys) {
    const std::vector<EnsoniqSound> sounds{test_sound("A", 8, 0, 21, 59), test_sound("B", 3000, 0, 60, 108)};
    auto file = encode_ensoniq_instrument("KEYS", sounds);
    ASSERT_TRUE(file.ok());
    const auto& b = file.value();
    /// Gives the word that entry index of a table leads to.
    const auto place = [&b](usize table, usize index) {
        const usize at = (table + 2 * index) * 2;
        return usize{b[at] * 256U + b[at + 2]} * 8;
    };
    EXPECT_EQ(place(50, 0), 328U);
    EXPECT_EQ(place(66, 1), 440U);
    EXPECT_EQ(place(66, 2), 440U + 152U);
    EXPECT_EQ(place(66, 3), 0U);
    for (usize key = 21; key <= 108; ++key) {
        EXPECT_EQ(b[(328 + 24 + key - 21) * 2], key < 60 ? 1 : 2) << key;
    }
}

/// No sounds, too many sounds, stereo audio, bad keys and a rate that is too low are refused.
TEST(EnsoniqInstrument, RefusesSoundsThatDoNotFit) {
    EXPECT_FALSE(encode_ensoniq_instrument("A", {}).ok());
    EXPECT_TRUE(encode_ensoniq_instrument("A", std::vector<EnsoniqSound>(127, test_sound("A", 8, 0, 60, 60))).ok());
    EXPECT_FALSE(encode_ensoniq_instrument("A", std::vector<EnsoniqSound>(128, test_sound("A", 8, 0, 60, 60))).ok());
    auto sound = test_sound("A", 100, 0, 60, 50);
    EXPECT_FALSE(encode_ensoniq_instrument("A", {&sound, 1}).ok());
    sound = test_sound("A", 100, 0, 10, 50);
    EXPECT_FALSE(encode_ensoniq_instrument("A", {&sound, 1}).ok());
    sound = test_sound("A", 100, 0, 60, 60);
    sound.audio.sample_rate = 2000;
    EXPECT_FALSE(encode_ensoniq_instrument("A", {&sound, 1}).ok());
    sound = test_sound("A", 100, 0, 60, 60);
    sound.audio.channels = 2;
    EXPECT_FALSE(encode_ensoniq_instrument("A", {&sound, 1}).ok());
}

}  // namespace
}  // namespace dc::formats
