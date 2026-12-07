// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <filesystem>

#include "bytes.hpp"

namespace {

using dc::ErrorCode;
using dc::formats::PcmAudio;
using dc::formats::SampleFormat;
using dc::formats::test::Bytes;

/// Builds a canonical 16-bit stereo WAV with two frames and a LIST chunk before the data.
std::vector<std::byte> canonical_wav() {
    Bytes b;
    b.text("RIFF").le(4 + 24 + 14 + 16, 4).text("WAVE");
    b.text("fmt ").le(16, 4).le(1, 2).le(2, 2).le(44100, 4).le(44100 * 4, 4).le(4, 2).le(16, 2);
    b.text("LIST").le(5, 4).text("INFOx").raw({0});  // Odd size, so one pad byte follows.
    b.text("data").le(8, 4).le(0x4000, 2).le(0xC000, 2).le(0x7FFF, 2).le(0x8000, 2);
    return b.get();
}

/// Makes test audio: a short ramp on each channel.
PcmAudio make_audio(std::uint16_t channels, std::size_t frames) {
    PcmAudio audio;
    audio.sample_rate = 48000;
    audio.channels = channels;
    for (std::size_t f = 0; f < frames; ++f) {
        for (std::uint16_t c = 0; c < channels; ++c) {
            audio.samples.push_back(std::sin(static_cast<float>(f * (c + 1)) * 0.1F) * 0.9F);
        }
    }
    return audio;
}

/// Checks that a hand-built WAV decodes to the expected samples, and that the LIST chunk is skipped.
TEST(Wav, DecodesCanonicalFile) {
    const auto audio = dc::formats::decode_wav(canonical_wav());
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    const auto& a = audio.value();
    EXPECT_EQ(a.sample_rate, 44100U);
    EXPECT_EQ(a.channels, 2U);
    EXPECT_EQ(a.source_format, SampleFormat::int16);
    ASSERT_EQ(a.frames(), 2U);
    EXPECT_FLOAT_EQ(a.samples[0], 0.5F);
    EXPECT_FLOAT_EQ(a.samples[1], -0.5F);
    EXPECT_FLOAT_EQ(a.samples[2], 32767.0F / 32768.0F);
    EXPECT_FLOAT_EQ(a.samples[3], -1.0F);
}

/// Checks a hand-built 24-bit WAVE_FORMAT_EXTENSIBLE file.
TEST(Wav, DecodesExtensible24) {
    Bytes b;
    b.text("RIFF").le(4 + 48 + 14, 4).text("WAVE");
    b.text("fmt ").le(40, 4).le(0xFFFE, 2).le(1, 2).le(96000, 4).le(96000 * 3, 4).le(3, 2).le(24, 2);
    b.le(22, 2).le(24, 2).le(4, 4).le(1, 2);
    b.raw({0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71});
    b.text("data").le(6, 4).raw({0x00, 0x00, 0x40, 0xFF, 0xFF, 0xFF});
    const auto audio = dc::formats::decode_wav(b.get());
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().source_format, SampleFormat::int24);
    EXPECT_EQ(audio.value().sample_rate, 96000U);
    ASSERT_EQ(audio.value().samples.size(), 2U);
    EXPECT_FLOAT_EQ(audio.value().samples[0], 0.5F);
    EXPECT_FLOAT_EQ(audio.value().samples[1], -1.0F / 8388608.0F);
}

/// Checks that a data size of 0xFFFFFFFF (a streamed file) uses the bytes that are present.
TEST(Wav, AcceptsStreamedSize) {
    Bytes b;
    b.text("RIFF").le(0xFFFFFFFF, 4).text("WAVE");
    b.text("fmt ").le(16, 4).le(1, 2).le(1, 2).le(8000, 4).le(16000, 4).le(2, 2).le(16, 2);
    b.text("data").le(0xFFFFFFFF, 4).le(0x4000, 2).le(0x2000, 2).raw({0x01});  // An incomplete last sample.
    const auto audio = dc::formats::decode_wav(b.get());
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().samples.size(), 2U);
}

/// Checks that each written format reads back with the same samples.
TEST(Wav, RoundTripsEachFormat) {
    struct Case {
        SampleFormat format;
        float tolerance;
    };
    for (const auto [format, tolerance] : std::array<Case, 5>{{{SampleFormat::uint8, 1.0F / 128.0F},
                                                               {SampleFormat::int16, 1.0F / 32768.0F},
                                                               {SampleFormat::int24, 1.0F / 8388608.0F},
                                                               {SampleFormat::int32, 1e-7F},
                                                               {SampleFormat::float32, 0.0F}}}) {
        for (const std::uint16_t channels : {std::uint16_t{1}, std::uint16_t{2}, std::uint16_t{6}}) {
            const auto in = make_audio(channels, 101);
            const auto bytes = dc::formats::encode_wav(in, format);
            ASSERT_TRUE(bytes.ok());
            const auto out = dc::formats::decode_wav(bytes.value());
            ASSERT_TRUE(out.ok()) << out.error().message;
            EXPECT_EQ(out.value().source_format, format);
            EXPECT_EQ(out.value().channels, channels);
            EXPECT_EQ(out.value().sample_rate, 48000U);
            ASSERT_EQ(out.value().samples.size(), in.samples.size());
            for (std::size_t i = 0; i < in.samples.size(); ++i) {
                ASSERT_NEAR(out.value().samples[i], in.samples[i], tolerance);
            }
        }
    }
}

/// Checks the header of a written 16-bit stereo file byte by byte.
TEST(Wav, WritesCanonicalHeader) {
    PcmAudio in;
    in.sample_rate = 44100;
    in.channels = 2;
    in.samples = {0.5F, -0.5F};
    const auto bytes = dc::formats::encode_wav(in, SampleFormat::int16);
    ASSERT_TRUE(bytes.ok());
    Bytes expected;
    expected.text("RIFF").le(40, 4).text("WAVE");
    expected.text("fmt ").le(16, 4).le(1, 2).le(2, 2).le(44100, 4).le(176400, 4).le(4, 2).le(16, 2);
    expected.text("data").le(4, 4).le(0x4000, 2).le(0xC000, 2);
    EXPECT_EQ(bytes.value(), expected.get());
}

/// Checks that bad data gives an error and does not crash, for each possible truncation.
TEST(Wav, RejectsBadData) {
    EXPECT_EQ(dc::formats::decode_wav({}).error().code, ErrorCode::parse);
    const auto good = canonical_wav();
    for (std::size_t n = 0; n < good.size(); ++n) {
        const auto result = dc::formats::decode_wav(std::span(good).first(n));
        static_cast<void>(result);  // Errors and short reads are both permitted; a crash is not.
    }
    auto rf64 = good;
    rf64[0] = std::byte{'R'};
    rf64[1] = std::byte{'F'};
    rf64[2] = std::byte{'6'};
    rf64[3] = std::byte{'4'};
    EXPECT_EQ(dc::formats::decode_wav(rf64).error().code, ErrorCode::unsupported);
    auto adpcm = good;
    adpcm[20] = std::byte{2};  // Format tag 2: Microsoft ADPCM.
    EXPECT_EQ(dc::formats::decode_wav(adpcm).error().code, ErrorCode::unsupported);
}

/// Checks that the writer refuses formats that WAV does not use and audio with no channels.
TEST(Wav, WriterRejectsBadInput) {
    const auto audio = make_audio(2, 4);
    EXPECT_FALSE(dc::formats::encode_wav(audio, SampleFormat::int8).ok());
    PcmAudio empty;
    empty.channels = 0;
    EXPECT_FALSE(dc::formats::encode_wav(empty, SampleFormat::int16).ok());
}

/// Checks writing and reading a file on disk.
TEST(Wav, FileRoundTrip) {
    const auto file = dc::formats::test::temp_file("wav_round_trip.wav");
    const auto in = make_audio(2, 1000);
    ASSERT_TRUE(dc::formats::write_wav(file, in, SampleFormat::float32).ok());
    const auto out = dc::formats::read_wav(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().samples, in.samples);
    EXPECT_EQ(dc::formats::read_wav(file).error().code, ErrorCode::not_found);
}

}  // namespace
