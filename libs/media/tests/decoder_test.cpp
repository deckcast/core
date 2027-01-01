// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encoder.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <vector>

#include "media_test_util.hpp"

using dc::f32;
using dc::f64;
using dc::s64;
using dc::ssize;
using dc::usize;

namespace {

using dc::media::Decoder;
using dc::media::test::TempFile;

/// Writes a 16-bit WAV test file and gives the audio in it.
dc::formats::PcmAudio write_wav(const TempFile& file, usize frames = 44100) {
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
    std::vector<f32> all;
    std::vector<f32> block(2 * 333);
    for (;;) {
        auto n = d.value()->read(block);
        ASSERT_TRUE(n.ok());
        if (n.value() == 0) {
            break;
        }
        all.insert(all.end(), block.begin(), block.begin() + static_cast<ssize>(n.value() * 2));
        EXPECT_EQ(d.value()->position(), static_cast<s64>(all.size() / 2));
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
        for (const s64 target : {s64{12345}, s64{100000}, s64{777}, s64{0}, s64{44100 * 2 + 1}}) {
            ASSERT_TRUE(d.value()->seek(target).ok());
            EXPECT_EQ(d.value()->position(), target);
            std::vector<f32> block(2 * 1000);
            auto n = d.value()->read(block);
            ASSERT_TRUE(n.ok());
            ASSERT_EQ(n.value(), 1000U);
            for (usize i = 0; i < block.size(); ++i) {
                ASSERT_EQ(block[i], in.samples[static_cast<usize>(target) * 2 + i])
                    << path << " target " << target << " sample " << i;
            }
        }
    }
}

/// Checks that a FLAC file gives the same samples with many threads, also after a seek and at the end.
TEST(Decoder, DecodesFlacWithThreads) {
    const TempFile flac("threads.flac");
    const auto in = dc::media::test::make_signal(44100, 44100 * 30);
    dc::media::EncoderOptions options;
    options.codec = dc::media::Codec::flac;
    ASSERT_TRUE(dc::media::encode_file(flac.path(), in, options).ok());
    dc::media::DecoderOptions threads;
    threads.threads = 4;
    const auto all = dc::media::decode_file(flac.path(), threads);
    ASSERT_TRUE(all.ok());
    EXPECT_TRUE(all.value().samples == in.samples);

    auto d = Decoder::open(flac.path(), threads);
    ASSERT_TRUE(d.ok());
    std::vector<f32> block(2 * 5000);
    // The last frames of the file need a second try in FFmpeg.
    for (const s64 target : {s64{900000}, s64{12345}, s64{44100 * 30 - 3000}, s64{0}, s64{44100 * 30 - 5000}}) {
        ASSERT_TRUE(d.value()->seek(target).ok());
        const auto n = d.value()->read(block);
        ASSERT_TRUE(n.ok());
        const auto from = static_cast<usize>(target) * 2;
        ASSERT_EQ(n.value(), std::min<usize>(5000, 44100 * 30 - static_cast<usize>(target)));
        EXPECT_TRUE(std::equal(block.begin(), block.begin() + static_cast<dc::ssize>(2 * n.value()),
                               in.samples.begin() + static_cast<dc::ssize>(from)))
            << target;
    }
}

/// Checks that a seek past the end gives no frames, and that reading works after a seek back.
TEST(Decoder, SeekPastEnd) {
    const TempFile file("past.wav");
    const auto in = write_wav(file, 1000);
    auto d = Decoder::open(file.path());
    ASSERT_TRUE(d.ok());
    ASSERT_TRUE(d.value()->seek(5000).ok());
    std::vector<f32> block(200);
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
    EXPECT_NEAR(static_cast<f64>(out.value().frames()), 48000.0, 64.0);
}

/// Checks that a channel mask sets the output speakers and their order: a stereo file goes to the front pair of 5.1,
/// and the other speakers are silent.
TEST(Decoder, MapsToChannelMask) {
    const TempFile file("mask.wav");
    const auto in = write_wav(file, 4410);
    namespace bit = dc::media::channel_bit;
    dc::media::DecoderOptions options;
    options.channel_mask =
        bit::front_left | bit::front_right | bit::front_center | bit::low_frequency | bit::back_left | bit::back_right;
    auto decoder = Decoder::open(file.path(), options);
    ASSERT_TRUE(decoder.ok()) << decoder.error().message;
    const auto mask = decoder.value()->info().channel_mask;
    EXPECT_TRUE(mask == 0 || mask == (bit::front_left | bit::front_right)) << mask;
    EXPECT_EQ(decoder.value()->channels(), 6U);
    std::vector<f32> out(4410 * 6);
    const auto n = decoder.value()->read(out);
    ASSERT_TRUE(n.ok());
    ASSERT_GT(n.value(), 1000);
    f64 front = 0.0;
    f64 rest = 0.0;
    for (usize f = 0; f < static_cast<usize>(n.value()); ++f) {
        front += std::abs(out[f * 6]) + std::abs(out[f * 6 + 1]);
        for (usize c = 2; c < 6; ++c) {
            rest += std::abs(out[f * 6 + c]);
        }
    }
    EXPECT_GT(front, 1.0);
    EXPECT_EQ(rest, 0.0);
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

/// Checks that a decoder for the bytes of a file in memory gives the same samples as the file.
TEST(DecoderMemory, DecodesSameAsFile) {
    const TempFile file("memory.wav");
    const auto in = write_wav(file);
    auto bytes = dc::read_file_bytes(file.path());
    ASSERT_TRUE(bytes.ok());
    auto d = Decoder::open_memory(bytes.value(), "memory.wav");
    ASSERT_TRUE(d.ok()) << d.error().message;
    EXPECT_EQ(d.value()->info().container, "wav");
    std::vector<f32> out;
    std::vector<f32> block(1000 * 2);
    for (;;) {
        auto got = d.value()->read(block);
        ASSERT_TRUE(got.ok());
        if (got.value() == 0) {
            break;
        }
        out.insert(out.end(), block.begin(), block.begin() + static_cast<ssize>(got.value() * 2));
    }
    EXPECT_EQ(out, in.samples);
}

/// Checks that a decoder in memory continues and seeks when the file is gone, as on a removed drive.
TEST(DecoderMemory, WorksAfterFileIsRemoved) {
    std::vector<f32> expected;
    dc::SharedBytes bytes;
    {
        const TempFile file("removed.wav");
        expected = write_wav(file).samples;
        auto read = dc::read_file_bytes(file.path());
        ASSERT_TRUE(read.ok());
        bytes = read.value();
    }  // The file is removed here.
    auto d = Decoder::open_memory(bytes, "removed.wav");
    ASSERT_TRUE(d.ok()) << d.error().message;
    ASSERT_TRUE(d.value()->seek(22050).ok());
    std::vector<f32> block(100 * 2);
    auto got = d.value()->read(block);
    ASSERT_TRUE(got.ok());
    ASSERT_EQ(got.value(), 100U);
    for (usize i = 0; i < block.size(); ++i) {
        EXPECT_EQ(block[i], expected[22050 * 2 + i]);
    }
}

/// Checks that no bytes and bytes that are not audio give errors.
TEST(DecoderMemory, RefusesBadBytes) {
    EXPECT_FALSE(Decoder::open_memory(nullptr, "none.wav").ok());
    auto empty = std::make_shared<const std::vector<dc::u8>>();
    EXPECT_FALSE(Decoder::open_memory(empty, "empty.wav").ok());
    auto junk = std::make_shared<const std::vector<dc::u8>>(4096, dc::u8{0x5A});
    EXPECT_FALSE(Decoder::open_memory(junk, "junk.bin").ok());
}
