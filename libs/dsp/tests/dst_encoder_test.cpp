// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dst.hpp>
#include <deckcast/dsp/dst_encoder.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <random>
#include <vector>

namespace {

using dc::f32;
using dc::f64;
using dc::u32;
using dc::u8;
using dc::usize;
using dc::dsp::DstDecoder;
using dc::dsp::DstEncoder;

/// Makes frames of DSD64 from sines through PcmToDsd: channel c gets a sine of 441 × (c + 1) Hz at 0.4. The result
/// is the frames back to back, each byte-interleaved by channel.
std::vector<u8> sine_frames(u32 channels, u32 frames) {
    constexpr u32 rate = 352'800;
    const usize n = static_cast<usize>(frames) * rate / 75;
    std::vector<f32> pcm(n * channels);
    for (usize i = 0; i < n; ++i) {
        for (u32 c = 0; c < channels; ++c) {
            const f64 hz = 441.0 * (c + 1);
            pcm[i * channels + c] =
                static_cast<f32>(0.4 * std::sin(2.0 * std::numbers::pi * hz * static_cast<f64>(i) / rate));
        }
    }
    auto conv = dc::dsp::PcmToDsd::make(rate, 2'822'400, channels);
    std::vector<std::vector<u8>> planar(channels);
    conv.value().process(pcm, planar);
    conv.value().finish(planar);
    const usize per = dc::dsp::kDstFrameBytesDsd64;
    std::vector<u8> out(static_cast<usize>(frames) * per * channels);
    for (usize b = 0; b < static_cast<usize>(frames) * per; ++b) {
        for (u32 c = 0; c < channels; ++c) {
            out[b * channels + c] = b < planar[c].size() ? planar[c][b] : u8{0x69};
        }
    }
    return out;
}

/// Encodes each frame, decodes it with DstDecoder and checks the bits. Gives the coded bytes in all.
usize round_trip(const std::vector<u8>& frames, u32 channels, u32 frame_bytes = dc::dsp::kDstFrameBytesDsd64,
                 dc::dsp::DstEncoderOptions options = {}) {
    DstEncoder encoder(channels, frame_bytes, options);
    DstDecoder decoder(channels, frame_bytes);
    const usize per = encoder.input_bytes();
    std::vector<u8> out(per);
    usize total = 0;
    for (usize at = 0; at + per <= frames.size(); at += per) {
        const std::span<const u8> frame(frames.data() + at, per);
        auto coded = encoder.encode(frame);
        EXPECT_TRUE(coded.ok()) << coded.error().message;
        if (!coded) {
            return 0;
        }
        EXPECT_FALSE(encoder.last_frame().verify_failed);
        EXPECT_LE(coded.value().size(), per + 1);
        auto ok = decoder.decode(coded.value(), out);
        EXPECT_TRUE(ok.ok()) << ok.error().message;
        EXPECT_TRUE(std::equal(out.begin(), out.end(), frame.begin())) << "frame at " << at;
        total += coded.value().size();
    }
    return total;
}

/// A stereo sine through PcmToDsd is coded to less than 55 % of its size and decodes to the same bits, with the check
/// decode on and off.
TEST(DstEncoder, CodesAStereoSine) {
    const auto frames = sine_frames(2, 4);
    const usize coded = round_trip(frames, 2);
    EXPECT_LT(coded, frames.size() * 55 / 100);
    dc::dsp::DstEncoderOptions fast;
    fast.verify = false;
    EXPECT_EQ(round_trip(frames, 2, dc::dsp::kDstFrameBytesDsd64, fast), coded);
}

/// One to six channels, and the filter orders 1, 8, 64 and 128, give the same bits after the decoder.
TEST(DstEncoder, CodesEachChannelCountAndOrder) {
    for (u32 channels = 1; channels <= 6; ++channels) {
        const auto frames = sine_frames(channels, 1);
        EXPECT_LT(round_trip(frames, channels), frames.size()) << channels << " channels";
    }
    const auto stereo = sine_frames(2, 1);
    for (const u32 order : {1U, 8U, 64U, 128U}) {
        dc::dsp::DstEncoderOptions options;
        options.order = order;
        EXPECT_GT(round_trip(stereo, 2, dc::dsp::kDstFrameBytesDsd64, options), 0U) << "order " << order;
    }
}

/// DSD silence is coded to a very small frame, and DSD128 frames work.
TEST(DstEncoder, CodesSilenceAndDsd128) {
    const std::vector<u8> silence(2 * dc::dsp::kDstFrameBytesDsd64, 0x69);
    EXPECT_LT(round_trip(silence, 2), 400U);
    const std::vector<u8> silence128(2 * 2 * dc::dsp::kDstFrameBytesDsd64, 0x69);
    EXPECT_LT(round_trip(silence128, 2, 2 * dc::dsp::kDstFrameBytesDsd64), 400U);
}

/// Random bits cannot be coded smaller, so the encoder stores the plain frame.
TEST(DstEncoder, StoresRandomBitsAsPlainDsd) {
    std::mt19937 rng(7);
    std::vector<u8> noise(2 * dc::dsp::kDstFrameBytesDsd64);
    for (auto& b : noise) {
        b = static_cast<u8>(rng());
    }
    DstEncoder encoder(2);
    auto coded = encoder.encode(noise);
    ASSERT_TRUE(coded.ok());
    EXPECT_FALSE(encoder.last_frame().coded);
    ASSERT_EQ(coded.value().size(), noise.size() + 1);
    EXPECT_EQ(coded.value()[0], 0);
    EXPECT_TRUE(std::equal(noise.begin(), noise.end(), coded.value().begin() + 1));
}

/// The DSD of the test vectors of the decoder is coded and decoded to the same bits.
TEST(DstEncoder, CodesTheDsdOfTheDecoderVectors) {
    for (const auto& [name, channels] :
         std::vector<std::pair<const char*, u32>>{{"v03_sine1k_2ch_3frames.dsd", 2}, {"v08_sine1k_5ch.dsd", 5}}) {
        std::ifstream in(std::filesystem::path(DC_DST_VECTORS) / name, std::ios::binary);
        const std::vector<u8> dsd{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        ASSERT_FALSE(dsd.empty()) << name;
        EXPECT_LT(round_trip(dsd, channels), dsd.size() / 2) << name;
    }
}

/// Bad sizes give invalid_argument.
TEST(DstEncoder, RefusesBadSizes) {
    EXPECT_EQ(DstEncoder(0).encode(std::vector<u8>(10)).error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(DstEncoder(2, 1000).encode(std::vector<u8>(2000)).error().code, dc::ErrorCode::invalid_argument);
    dc::dsp::DstEncoderOptions options;
    options.order = 0;
    EXPECT_EQ(DstEncoder(2, dc::dsp::kDstFrameBytesDsd64, options).encode(std::vector<u8>(9408)).error().code,
              dc::ErrorCode::invalid_argument);
    EXPECT_EQ(DstEncoder(2).encode(std::vector<u8>(9407)).error().code, dc::ErrorCode::invalid_argument);
}

}  // namespace
