// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dst.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using dc::u32;
using dc::u8;
using dc::usize;
using dc::dsp::DstDecoder;

/// One test vector: its name, its channels and the size of each frame.
struct Vector {
    const char* name;
    u32 channels;
    std::vector<usize> frames;
};

/// Reads a file of the vector folder.
std::vector<u8> read_vector(const std::string& file) {
    std::ifstream in(std::filesystem::path(DC_DST_VECTORS) / file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Decodes each vector frame by frame, and compares the DSD with the expected DSD byte for byte.
TEST(DstDecoder, DecodesTheVectors) {
    const std::vector<Vector> vectors{
        {"v01_uncoded_silence_2ch", 2, {9409}},
        {"v02_coded_silence_2ch", 2, {138}},
        {"v03_sine1k_2ch_3frames", 2, {3153, 3190, 3186}},
        {"v04_minimal_flat_2ch", 2, {9415}},
        {"v05_sine1k_2ch_onetable_halfprob", 2, {3604}},
        {"v06_features_2ch", 2, {5663}},
        {"v07_shared_segments_2ch", 2, {3536}},
        {"v08_sine1k_5ch", 5, {8528}},
    };
    for (const auto& v : vectors) {
        const auto dst = read_vector(std::string(v.name) + ".dst");
        const auto dsd = read_vector(std::string(v.name) + ".dsd");
        DstDecoder decoder(v.channels);
        ASSERT_EQ(dsd.size(), decoder.output_bytes() * v.frames.size()) << v.name;
        std::vector<u8> out(decoder.output_bytes());
        usize at = 0;
        for (usize f = 0; f < v.frames.size(); ++f) {
            ASSERT_LE(at + v.frames[f], dst.size()) << v.name;
            auto ok = decoder.decode(std::span(dst).subspan(at, v.frames[f]), out);
            ASSERT_TRUE(ok.ok()) << v.name << " frame " << f << ": " << ok.error().message;
            EXPECT_TRUE(std::equal(out.begin(), out.end(), dsd.begin() + static_cast<std::ptrdiff_t>(f * out.size())))
                << v.name << " frame " << f;
            EXPECT_EQ(decoder.last_frame().coded, v.frames[f] != 9409) << v.name;
            at += v.frames[f];
        }
        EXPECT_EQ(at, dst.size()) << v.name;
    }
}

/// Checks the facts of a coded frame with every optional feature.
TEST(DstDecoder, GivesTheFrameFacts) {
    const auto dst = read_vector("v08_sine1k_5ch.dst");
    DstDecoder decoder(5);
    std::vector<u8> out(decoder.output_bytes());
    ASSERT_TRUE(decoder.decode(dst, out).ok());
    EXPECT_TRUE(decoder.last_frame().coded);
    EXPECT_EQ(decoder.last_frame().filters, 5U);
    EXPECT_EQ(decoder.last_frame().tables, 5U);
    EXPECT_GT(decoder.last_frame().header_bits, 50U);
}

/// Checks the refusals: bad settings, a short frame, plain frames with stuffing or short data, a coded frame cut
/// short, a coded frame with extra bytes, and a first code bit of 1. A bad frame gives DSD silence.
TEST(DstDecoder, RefusesBadFrames) {
    std::vector<u8> out(2 * dc::dsp::kDstFrameBytesDsd64);
    EXPECT_EQ(DstDecoder(0).decode(std::vector<u8>{0, 0}, out).error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(DstDecoder(7).decode(std::vector<u8>{0, 0}, out).error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(DstDecoder(2, 1000).decode(std::vector<u8>{0, 0}, out).error().code, dc::ErrorCode::invalid_argument);
    DstDecoder decoder(2);
    std::vector<u8> small(10);
    EXPECT_EQ(decoder.decode(std::vector<u8>{0, 0}, small).error().code, dc::ErrorCode::invalid_argument);

    EXPECT_EQ(decoder.decode(std::vector<u8>(1, 0x80), out).error().code, dc::ErrorCode::parse);
    EXPECT_EQ(decoder.decode(std::vector<u8>{0x01, 0x55}, out).error().code, dc::ErrorCode::parse);
    EXPECT_EQ(out[0], 0x69);

    // A plain frame with 3 bytes of DSD: the rest is silence.
    ASSERT_TRUE(decoder.decode(std::vector<u8>{0x40, 1, 2, 3}, out).ok());
    EXPECT_EQ(out[0], 1);
    EXPECT_EQ(out[2], 3);
    EXPECT_EQ(out[3], 0x69);

    auto coded = std::vector<u8>{0xFF, 0xFF};
    EXPECT_EQ(decoder.decode(coded, out).error().code, dc::ErrorCode::parse);

    const auto good = std::vector<u8>(read_vector("v02_coded_silence_2ch.dst"));
    auto cut = std::vector<u8>(good.begin(), good.begin() + 4);
    EXPECT_EQ(decoder.decode(cut, out).error().code, dc::ErrorCode::parse);
    EXPECT_EQ(out[0], 0x69);
    auto padded = good;
    padded.resize(good.size() + 8, 0);
    EXPECT_EQ(decoder.decode(padded, out).error().code, dc::ErrorCode::parse);

    // Set the first code bit: the bit just after the header.
    ASSERT_TRUE(decoder.decode(good, out).ok());
    const usize header = decoder.last_frame().header_bits;
    auto flipped = good;
    flipped[header / 8] = static_cast<u8>(flipped[header / 8] | (0x80U >> (header % 8)));
    EXPECT_EQ(decoder.decode(flipped, out).error().code, dc::ErrorCode::parse);
}

}  // namespace
