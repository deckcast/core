// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/wav.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encoder.hpp>

#include <gtest/gtest.h>

#include <fstream>
#include <vector>

#include "media_test_util.hpp"

namespace {

using dc::media::Decoder;
using dc::media::test::TempFile;

/// Writes a 16-bit WAV test file and gives the audio in it.
dc::formats::PcmAudio write_wav(const TempFile& file, std::size_t frames = 44100) {
    auto audio = dc::media::test::make_signal(44100, frames);
    EXPECT_TRUE(dc::formats::write_wav(file.path(), audio, dc::formats::SampleFormat::int16).ok());
    return audio;
}

/// Checks that a WAV file decodes to exactly the samples that dc_formats wrote.
TEST(Decoder, DecodesWavExactly) {
    const TempFile file("exact.wav");
    const auto in = write_wav(file);
    const auto out = dc::media::decode_file(file.path());
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().sample_rate, 44100U);
    EXPECT_EQ(out.value().channels, 2U);
    EXPECT_EQ(out.value().samples, in.samples);
}

/// Checks the media information.
TEST(Decoder, GivesInfo) {
    const TempFile file("info.wav");
    write_wav(file);
    auto d = Decoder::open(file.path());
    ASSERT_TRUE(d.ok()) << d.error().message;
    const auto& info = d.value()->info();
    EXPECT_EQ(info.container, "wav");
    EXPECT_EQ(info.codec, "pcm_s16le");
    EXPECT_EQ(info.sample_rate, 44100U);
    EXPECT_EQ(info.channels, 2U);
    ASSERT_TRUE(info.duration_s);
    EXPECT_NEAR(*info.duration_s, 1.0, 1e-3);
    EXPECT_EQ(info.bit_rate, 44100 * 2 * 16);
}

/// Checks that read() fills whole frames in small blocks and reports the position.
TEST(Decoder, ReadsInBlocks) {
    const TempFile file("blocks.wav");
    const auto in = write_wav(file, 10000);
    auto d = Decoder::open(file.path());
    ASSERT_TRUE(d.ok());
    std::vector<float> all;
    std::vector<float> block(2 * 333);
    for (;;) {
        auto n = d.value()->read(block);
        ASSERT_TRUE(n.ok());
        if (n.value() == 0) {
            break;
        }
        all.insert(all.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(n.value() * 2));
        EXPECT_EQ(d.value()->position(), static_cast<std::int64_t>(all.size() / 2));
    }
    EXPECT_EQ(all, in.samples);
}

/// Checks that a seek in a FLAC file is exact to the frame.
TEST(Decoder, SeeksExactly) {
    const TempFile wav("seek.wav");
    const TempFile flac("seek.flac");
    const auto in = write_wav(wav, 44100 * 3);
    dc::media::EncoderOptions options;
    options.codec = dc::media::Codec::flac;
    ASSERT_TRUE(dc::media::encode_file(flac.path(), in, options).ok());
    for (const auto& path : {wav.path(), flac.path()}) {
        auto d = Decoder::open(path);
        ASSERT_TRUE(d.ok());
        for (const std::int64_t target : {std::int64_t{12345}, std::int64_t{100000}, std::int64_t{777}, std::int64_t{0},
                                          std::int64_t{44100 * 2 + 1}}) {
            ASSERT_TRUE(d.value()->seek(target).ok());
            EXPECT_EQ(d.value()->position(), target);
            std::vector<float> block(2 * 1000);
            auto n = d.value()->read(block);
            ASSERT_TRUE(n.ok());
            ASSERT_EQ(n.value(), 1000U);
            for (std::size_t i = 0; i < block.size(); ++i) {
                ASSERT_EQ(block[i], in.samples[static_cast<std::size_t>(target) * 2 + i])
                    << path << " target " << target << " sample " << i;
            }
        }
    }
}

/// Checks that a seek past the end gives no frames, and that reading works after a seek back.
TEST(Decoder, SeekPastEnd) {
    const TempFile file("past.wav");
    const auto in = write_wav(file, 1000);
    auto d = Decoder::open(file.path());
    ASSERT_TRUE(d.ok());
    ASSERT_TRUE(d.value()->seek(5000).ok());
    std::vector<float> block(200);
    auto n = d.value()->read(block);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), 0U);
    ASSERT_TRUE(d.value()->seek(10).ok());
    n = d.value()->read(block);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), 100U);
    EXPECT_EQ(block[0], in.samples[20]);
}

/// Checks resampling and down-mixing.
TEST(Decoder, ResamplesAndDownmixes) {
    const TempFile file("resample.wav");
    write_wav(file, 44100);
    dc::media::DecoderOptions options;
    options.sample_rate = 48000;
    options.channels = 1;
    const auto out = dc::media::decode_file(file.path(), options);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().sample_rate, 48000U);
    EXPECT_EQ(out.value().channels, 1U);
    EXPECT_NEAR(static_cast<double>(out.value().frames()), 48000.0, 64.0);
}

/// Checks the errors for a missing file and for a file that is not audio.
TEST(Decoder, ReportsErrors) {
    const auto missing = Decoder::open(dc::media::test::temp_file("does_not_exist.wav"));
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, dc::ErrorCode::not_found);

    const TempFile text("not_audio.txt");
    {
        std::ofstream out(text.path());
        out << "This is not an audio file.\n";
    }
    EXPECT_FALSE(Decoder::open(text.path()).ok());
}

}  // namespace
