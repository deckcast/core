// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/dsd.hpp>

#include <gtest/gtest.h>

#include <filesystem>

#include "bytes.hpp"

namespace {

using dc::ErrorCode;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;
using dc::formats::DsdAudio;
using dc::formats::DsdCompression;
using dc::formats::test::Bytes;

/// Makes DSD audio with a different byte pattern on each channel.
DsdAudio make_audio(usize channels, u64 samples) {
    DsdAudio audio;
    audio.samples = samples;
    for (usize c = 0; c < channels; ++c) {
        std::vector<u8> bytes(static_cast<usize>((samples + 7) / 8));
        for (usize i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<u8>((i * 37U + c * 101U + 11U) & 0xFFU);
        }
        audio.channels.push_back(std::move(bytes));
    }
    return audio;
}

/// Builds a stereo DSDIFF file with DST compression and the given frames.
std::vector<std::byte> dst_file(const std::vector<std::vector<int>>& frames) {
    Bytes dst;
    dst.text("FRTE").be(6, 8).be(frames.size(), 4).be(75, 2);
    for (const auto& f : frames) {
        dst.text("DSTF").be(f.size(), 8);
        for (const int v : f) {
            dst.raw({v});
        }
        if (f.size() % 2 != 0) {
            dst.raw({0});
        }
    }
    Bytes prop;
    prop.text("SND ");
    prop.text("FS  ").be(4, 8).be(dc::formats::kDsd64Rate, 4);
    prop.text("CHNL").be(10, 8).be(2, 2).text("SLFTSRGT");
    prop.text("CMPR").be(6, 8).text("DST ").raw({1, 'X'});
    Bytes body;
    body.text("DSD ");
    body.text("FVER").be(4, 8).be(0x01050000, 4);
    body.text("PROP").be(prop.get().size(), 8);
    for (const std::byte b : prop.get()) {
        body.raw({static_cast<int>(b)});
    }
    body.text("DST ").be(dst.get().size(), 8);
    for (const std::byte b : dst.get()) {
        body.raw({static_cast<int>(b)});
    }
    Bytes file;
    file.text("FRM8").be(body.get().size(), 8);
    for (const std::byte b : body.get()) {
        file.raw({static_cast<int>(b)});
    }
    return file.get();
}

/// Checks the bit reversal of DSF bytes.
TEST(Dsd, ReverseBitsSwapsTheOrder) {
    EXPECT_EQ(dc::formats::reverse_bits(0x01), 0x80);
    EXPECT_EQ(dc::formats::reverse_bits(0x69), 0x96);
    EXPECT_EQ(dc::formats::reverse_bits(0xF0), 0x0F);
    for (u32 b = 0; b < 256; ++b) {
        EXPECT_EQ(dc::formats::reverse_bits(dc::formats::reverse_bits(static_cast<u8>(b))), b);
    }
}

/// Checks that a DSF encode and decode keeps the bytes, for 1, 2 and 6 channels.
TEST(Dsd, DsfRoundTripKeepsTheBytes) {
    for (const usize channels : {1U, 2U, 6U}) {
        // 70000 samples: more than two 4096-byte blocks, and a part byte at the end.
        const DsdAudio audio = make_audio(channels, 70'003);
        auto bytes = dc::formats::encode_dsf(audio);
        ASSERT_TRUE(bytes.ok()) << bytes.error().message;
        auto info = dc::formats::probe_dsd(bytes.value());
        ASSERT_TRUE(info.ok()) << info.error().message;
        EXPECT_FALSE(info.value().dsdiff);
        EXPECT_EQ(info.value().channels, channels);
        EXPECT_EQ(info.value().samples, 70'003U);
        EXPECT_EQ(info.value().sample_rate, dc::formats::kDsd64Rate);
        EXPECT_EQ(info.value().dsf_channel_type, dc::formats::dsf_channel_type(channels));
        auto back = dc::formats::decode_dsf(bytes.value());
        ASSERT_TRUE(back.ok()) << back.error().message;
        EXPECT_EQ(back.value().samples, audio.samples);
        EXPECT_EQ(back.value().channels, audio.channels);
    }
}

/// Checks that DSF puts the first sample in bit 0.
TEST(Dsd, DsfStoresTheFirstSampleInBitZero) {
    DsdAudio audio;
    audio.samples = 8;
    audio.channels = {{0x80}};
    auto bytes = dc::formats::encode_dsf(audio);
    ASSERT_TRUE(bytes.ok());
    auto info = dc::formats::probe_dsd(bytes.value());
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(bytes.value()[static_cast<usize>(info.value().data_offset)], std::byte{0x01});
}

/// Checks that a DSDIFF encode and decode keeps the bytes, the rate and the channel IDs.
TEST(Dsd, DsdiffRoundTripKeepsTheBytesAndIds) {
    DsdAudio audio = make_audio(2, 12'345 * 8);
    audio.sample_rate = dc::formats::kDsd64Rate * 2;
    auto bytes = dc::formats::encode_dsdiff(audio);
    ASSERT_TRUE(bytes.ok()) << bytes.error().message;
    auto info = dc::formats::probe_dsd(bytes.value());
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_TRUE(info.value().dsdiff);
    EXPECT_EQ(info.value().compression, DsdCompression::none);
    EXPECT_EQ(info.value().sample_rate, dc::formats::kDsd64Rate * 2);
    auto back = dc::formats::decode_dsdiff(bytes.value());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().channels, audio.channels);
    EXPECT_EQ(back.value().samples, audio.samples);
    EXPECT_EQ(back.value().channel_ids, (std::vector<std::string>{"SLFT", "SRGT"}));
}

/// Checks that DSF and DSDIFF files written to disk read back the same.
TEST(Dsd, FilesRoundTripThroughDisk) {
    const DsdAudio audio = make_audio(2, 4096);
    const auto dsf = dc::formats::test::temp_file("dsd.dsf");
    const auto dff = dc::formats::test::temp_file("dsd.dff");
    ASSERT_TRUE(dc::formats::write_dsf(dsf, audio).ok());
    ASSERT_TRUE(dc::formats::write_dsdiff(dff, audio).ok());
    auto a = dc::formats::read_dsd(dsf);
    auto b = dc::formats::read_dsd(dff);
    ASSERT_TRUE(a.ok());
    ASSERT_TRUE(b.ok());
    EXPECT_EQ(a.value().channels, audio.channels);
    EXPECT_EQ(b.value().channels, audio.channels);
    std::filesystem::remove(dsf);
    std::filesystem::remove(dff);
}

/// Checks that a DST file gives its frames and its sample count, and refuses a plain decode.
TEST(Dsd, DstFramesComeOutWithoutADecode) {
    const auto file = dst_file({{1, 2, 3}, {4, 5, 6, 7}});
    auto info = dc::formats::probe_dsd(file);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().compression, DsdCompression::dst);
    EXPECT_EQ(info.value().dst_frames, 2U);
    EXPECT_EQ(info.value().samples, 2ULL * dc::formats::kDsd64Rate / 75);
    auto frames = dc::formats::read_dst_frames(file);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 2U);
    EXPECT_EQ(frames.value()[0].size(), 3U);
    EXPECT_EQ(frames.value()[1][3], std::byte{7});
    auto plain = dc::formats::decode_dsdiff(file);
    ASSERT_FALSE(plain.ok());
    EXPECT_EQ(plain.error().code, ErrorCode::unsupported);
}

/// Checks the errors for bad files, bad audio and cut files.
TEST(Dsd, BadInputGivesErrors) {
    const std::vector<std::byte> junk(64, std::byte{0x41});
    auto probe = dc::formats::probe_dsd(junk);
    ASSERT_FALSE(probe.ok());
    EXPECT_EQ(probe.error().code, ErrorCode::parse);

    DsdAudio none;
    EXPECT_EQ(dc::formats::encode_dsf(none).error().code, ErrorCode::invalid_argument);
    DsdAudio short_channel = make_audio(2, 64);
    short_channel.channels[1].pop_back();
    EXPECT_EQ(dc::formats::encode_dsdiff(short_channel).error().code, ErrorCode::invalid_argument);
    DsdAudio bad_rate = make_audio(1, 64);
    bad_rate.sample_rate = 44'100;
    EXPECT_EQ(dc::formats::encode_dsf(bad_rate).error().code, ErrorCode::invalid_argument);

    // A file cut in its data must not read past the end.
    auto bytes = dc::formats::encode_dsf(make_audio(2, 80'000));
    ASSERT_TRUE(bytes.ok());
    bytes.value().resize(bytes.value().size() / 2);
    EXPECT_FALSE(dc::formats::decode_dsf(bytes.value()).ok());
    auto dff = dc::formats::encode_dsdiff(make_audio(2, 80'000));
    ASSERT_TRUE(dff.ok());
    dff.value().resize(dff.value().size() / 2);
    EXPECT_FALSE(dc::formats::decode_dsdiff(dff.value()).ok());
    EXPECT_EQ(dc::formats::read_dst_frames(dc::formats::encode_dsf(make_audio(1, 8)).value()).error().code,
              ErrorCode::invalid_argument);
}

}  // namespace
