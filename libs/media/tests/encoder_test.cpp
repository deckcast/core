// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encoder.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

#include "media_test_util.hpp"

using dc::f64;
using dc::usize;

namespace {

using dc::media::Codec;
using dc::media::EncoderOptions;
using dc::media::test::TempFile;

/// Gives the value of a tag, with the key compared without case, or an empty text.
std::string find_tag(const dc::media::MediaInfo& info, std::string key) {
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    key = lower(key);
    for (const auto& [k, v] : info.tags) {
        if (lower(k) == key) {
            return v;
        }
    }
    return {};
}

/// Checks that the native encoders, which each FFmpeg build has, are present.
TEST(Encoder, HasNativeEncoders) {
    EXPECT_TRUE(dc::media::has_encoder(Codec::flac));
    EXPECT_TRUE(dc::media::has_encoder(Codec::aac));
    EXPECT_TRUE(dc::media::has_encoder(Codec::alac));
    EXPECT_FALSE(dc::media::ffmpeg_version().empty());
    EXPECT_STREQ(dc::media::file_extension(Codec::opus), ".opus");
}

/// Checks that FLAC and ALAC give back exactly the 16-bit input, and keep the tags.
TEST(Encoder, LosslessRoundTrip) {
    const auto in = dc::media::test::make_signal(44100, 44100 + 123);
    for (const Codec codec : {Codec::flac, Codec::alac, Codec::wav}) {
        const TempFile file(std::string("lossless") + dc::media::file_extension(codec));
        EncoderOptions options;
        options.codec = codec;
        options.tags = {{"artist", "Test Artist"}, {"title", "Test Title"}};
        auto written = dc::media::encode_file(file.path(), in, options);
        ASSERT_TRUE(written.ok()) << written.error().message;
        EXPECT_FALSE(std::filesystem::exists(file.path().string() + ".tmp"));

        auto d = dc::media::Decoder::open(file.path());
        ASSERT_TRUE(d.ok()) << d.error().message;
        EXPECT_EQ(find_tag(d.value()->info(), "artist"), "Test Artist");
        EXPECT_EQ(find_tag(d.value()->info(), "title"), "Test Title");
        const auto out = dc::media::decode_file(file.path());
        ASSERT_TRUE(out.ok());
        EXPECT_EQ(out.value().samples, in.samples) << dc::media::file_extension(codec);
    }
}

/// Checks that 24-bit FLAC keeps 24-bit values.
TEST(Encoder, Flac24Bit) {
    dc::formats::PcmAudio in;
    in.sample_rate = 96000;
    in.channels = 1;
    for (int i = 0; i < 9600; ++i) {
        in.samples.push_back(dc::formats::int_to_float((i * 7919) % 8388608 - 4194304, 24));
    }
    const TempFile file("deep.flac");
    EncoderOptions options;
    options.codec = Codec::flac;
    options.bits_per_sample = 24;
    ASSERT_TRUE(dc::media::encode_file(file.path(), in, options).ok());
    const auto out = dc::media::decode_file(file.path());
    ASSERT_TRUE(out.ok());
    EXPECT_EQ(out.value().sample_rate, 96000U);
    EXPECT_EQ(out.value().samples, in.samples);
}

/// Checks each lossy codec that this build has: the length stays the same (gapless) within one
/// codec frame, and the level of each channel stays near the input level.
TEST(Encoder, LossyRoundTrip) {
    const auto in = dc::media::test::make_signal(44100, 44100 * 2);
    int tested = 0;
    for (const Codec codec : {Codec::mp3, Codec::aac, Codec::opus, Codec::vorbis}) {
        if (!dc::media::has_encoder(codec)) {
            continue;  // Optional encoders; the vcpkg build has all of them.
        }
        ++tested;
        const std::string ext = dc::media::file_extension(codec);
        const TempFile file("lossy" + ext);
        EncoderOptions options;
        options.codec = codec;
        options.bit_rate = 192000;
        auto written = dc::media::encode_file(file.path(), in, options);
        ASSERT_TRUE(written.ok()) << ext << ": " << written.error().message;

        dc::media::DecoderOptions decode_options;
        decode_options.sample_rate = 44100;  // Opus decodes at 48 kHz.
        const auto out = dc::media::decode_file(file.path(), decode_options);
        ASSERT_TRUE(out.ok()) << ext << ": " << out.error().message;
        ASSERT_EQ(out.value().channels, 2U) << ext;
        EXPECT_NEAR(static_cast<f64>(out.value().frames()), static_cast<f64>(in.frames()), 2048.0) << ext;
        const usize to = std::min(in.frames(), out.value().frames()) - 4096;
        for (usize ch = 0; ch < 2; ++ch) {
            const f64 want = dc::media::test::channel_rms(in, ch, 4096, to);
            const f64 got = dc::media::test::channel_rms(out.value(), ch, 4096, to);
            EXPECT_NEAR(got, want, want * 0.1) << ext << " channel " << ch;
        }
    }
    EXPECT_GE(tested, 1);
}

/// Checks that an encoder that does not finish leaves no file.
TEST(Encoder, AbandonedFileIsRemoved) {
    const TempFile file("abandoned.flac");
    {
        EncoderOptions options;
        options.codec = Codec::flac;
        auto e = dc::media::Encoder::create(file.path(), options);
        ASSERT_TRUE(e.ok());
        const auto in = dc::media::test::make_signal(44100, 1000);
        ASSERT_TRUE(e.value()->write(in.samples).ok());
    }
    EXPECT_FALSE(std::filesystem::exists(file.path()));
    EXPECT_FALSE(std::filesystem::exists(file.path().string() + ".tmp"));
}

/// Checks that bad options give an error.
TEST(Encoder, RejectsBadOptions) {
    EncoderOptions options;
    options.channels = 0;
    const auto e = dc::media::Encoder::create(dc::media::test::temp_file("bad.flac"), options);
    ASSERT_FALSE(e.ok());
    EXPECT_EQ(e.error().code, dc::ErrorCode::invalid_argument);
}

}  // namespace
