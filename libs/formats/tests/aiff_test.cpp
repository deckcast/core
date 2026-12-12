// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/aiff.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "bytes.hpp"

using dc::f32;
using dc::f64;
using dc::u16;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::formats::PcmAudio;
using dc::formats::SampleFormat;
using dc::formats::test::Bytes;

/// The 80-bit extended value of 44100.
constexpr std::array<int, 10> rate_44100{0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0};

/// Appends the 80-bit sample rate 44100 to a buffer.
Bytes& add_rate(Bytes& b) {
    for (const int v : rate_44100) {
        b.raw({v});
    }
    return b;
}

/// Makes test audio: a short sine on each channel.
PcmAudio make_audio(u16 channels, usize frames) {
    PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = channels;
    for (usize f = 0; f < frames; ++f) {
        for (u16 c = 0; c < channels; ++c) {
            audio.samples.push_back(std::sin(static_cast<f32>(f * (c + 2)) * 0.07F) * 0.8F);
        }
    }
    return audio;
}

/// Checks the 80-bit extended conversion with known values.
TEST(Aiff, ExtendedConversion) {
    std::array<std::byte, 10> bytes{};
    for (usize i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<std::byte>(rate_44100[i]);
    }
    EXPECT_DOUBLE_EQ(dc::formats::extended_to_double(bytes), 44100.0);
    EXPECT_EQ(dc::formats::double_to_extended(44100.0), bytes);
    for (const f64 rate : {8000.0, 22050.0, 48000.0, 88200.0, 96000.0, 192000.0, 0.5}) {
        EXPECT_DOUBLE_EQ(dc::formats::extended_to_double(dc::formats::double_to_extended(rate)), rate);
    }
    EXPECT_DOUBLE_EQ(dc::formats::extended_to_double(dc::formats::double_to_extended(0.0)), 0.0);
}

/// Checks a hand-built 16-bit stereo AIFF file, with an SSND offset.
TEST(Aiff, DecodesAiff16) {
    Bytes b;
    b.text("FORM").be(4 + 26 + 22, 4).text("AIFF");
    b.text("COMM").be(18, 4).be(2, 2).be(2, 4).be(16, 2);
    add_rate(b);
    b.text("SSND").be(14, 4).be(2, 4).be(0, 4).raw({0xEE, 0xEE});  // Two offset bytes.
    b.be(0x4000, 2).be(0xC000, 2).be(0x7FFF, 2).be(0x8000, 2);
    // The chunk size above counts 8 header bytes, 2 offset bytes and 4 samples less 2: the last frame is cut.
    const auto audio = dc::formats::decode_aiff(b.get());
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    const auto& a = audio.value();
    EXPECT_EQ(a.sample_rate, 44100U);
    EXPECT_EQ(a.channels, 2U);
    EXPECT_EQ(a.source_format, SampleFormat::int16);
    ASSERT_EQ(a.frames(), 1U);
    EXPECT_FLOAT_EQ(a.samples[0], 0.5F);
    EXPECT_FLOAT_EQ(a.samples[1], -0.5F);
}

/// Checks a hand-built AIFF-C file with little-endian samples (sowt).
TEST(Aiff, DecodesSowt) {
    Bytes b;
    b.text("FORM").be(4 + 12 + 32 + 20, 4).text("AIFC");
    b.text("FVER").be(4, 4).be(0xA2805140, 4);
    b.text("COMM").be(24, 4).be(1, 2).be(2, 4).be(16, 2);
    add_rate(b);
    b.text("sowt").raw({0x00, 0x00});  // An empty compression name, padded.
    b.text("SSND").be(12, 4).be(0, 4).be(0, 4).le(0x4000, 2).le(0xC000, 2);
    const auto audio = dc::formats::decode_aiff(b.get());
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    ASSERT_EQ(audio.value().samples.size(), 2U);
    EXPECT_FLOAT_EQ(audio.value().samples[0], 0.5F);
    EXPECT_FLOAT_EQ(audio.value().samples[1], -0.5F);
}

/// Checks that each written format reads back with the same samples.
TEST(Aiff, RoundTripsEachFormat) {
    struct Case {
        SampleFormat format;
        f32 tolerance;
    };
    for (const auto [format, tolerance] : std::array<Case, 5>{{{SampleFormat::int8, 1.0F / 128.0F},
                                                               {SampleFormat::int16, 1.0F / 32768.0F},
                                                               {SampleFormat::int24, 1.0F / 8388608.0F},
                                                               {SampleFormat::int32, 1e-7F},
                                                               {SampleFormat::float32, 0.0F}}}) {
        for (const u16 channels : {u16{1}, u16{2}, u16{3}}) {
            const auto in = make_audio(channels, 77);
            const auto bytes = dc::formats::encode_aiff(in, format);
            ASSERT_TRUE(bytes.ok());
            const auto out = dc::formats::decode_aiff(bytes.value());
            ASSERT_TRUE(out.ok()) << out.error().message;
            EXPECT_EQ(out.value().source_format, format);
            EXPECT_EQ(out.value().channels, channels);
            EXPECT_EQ(out.value().sample_rate, 44100U);
            ASSERT_EQ(out.value().samples.size(), in.samples.size());
            for (usize i = 0; i < in.samples.size(); ++i) {
                ASSERT_NEAR(out.value().samples[i], in.samples[i], tolerance);
            }
        }
    }
}

/// Checks that bad data gives an error and does not crash, for each possible truncation.
TEST(Aiff, RejectsBadData) {
    EXPECT_EQ(dc::formats::decode_aiff({}).error().code, ErrorCode::parse);
    const auto good = dc::formats::encode_aiff(make_audio(2, 10), SampleFormat::float32);
    ASSERT_TRUE(good.ok());
    for (usize n = 0; n < good.value().size(); ++n) {
        const auto result = dc::formats::decode_aiff(std::span(good.value()).first(n));
        static_cast<void>(result);
    }
    auto ima = good.value();
    // The compression type follows FORM (12), FVER (12), the COMM header (8) and 18 COMM bytes.
    ima[50] = std::byte{'i'};
    ima[51] = std::byte{'m'};
    ima[52] = std::byte{'a'};
    ima[53] = std::byte{'4'};
    EXPECT_EQ(dc::formats::decode_aiff(ima).error().code, ErrorCode::unsupported);
}

/// Checks writing and reading a file on disk.
TEST(Aiff, FileRoundTrip) {
    const auto file = dc::formats::test::temp_file("aiff_round_trip.aiff");
    const auto in = make_audio(2, 500);
    ASSERT_TRUE(dc::formats::write_aiff(file, in, SampleFormat::float32).ok());
    const auto out = dc::formats::read_aiff(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().samples, in.samples);
}

}  // namespace
