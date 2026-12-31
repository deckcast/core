// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The tests of the CHD reader and of its FLAC decoder. CI also checks the reader with files of chdman; see
// tools/game_disc_check.py.

#include "chd_images.hpp"
#include "flac_writer.hpp"

#include "../src/bit_reader.hpp"
#include "../src/codecs.hpp"
#include "../src/flac_frame.hpp"

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/packed_image.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

using test::BitWriter;
using test::ChdContents;
using test::flac_fixed;
using test::flac_header;
using test::flac_residual;

/// A test with one CHD file.
class Chd : public ::testing::Test {
protected:
    /// Gives the file a name from the test.
    void SetUp() override {
        file_ = std::filesystem::temp_directory_path() /
                (std::string("dc_chd_") + ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".chd");
    }
    /// Removes the file.
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove(file_, ignored);
    }
    /// Writes the file and gives its path.
    const std::filesystem::path& write(const std::vector<u8>& bytes) const {
        std::ofstream out(file_, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return file_;
    }

private:
    std::filesystem::path file_;
};

/// Compresses bytes as raw deflate data.
std::vector<u8> deflate(std::span<const u8> bytes) {
    auto out = detail::deflate_block(bytes, detail::DeflateWrap::raw, 9);
    EXPECT_TRUE(out.ok());
    return out.ok() ? std::move(out).value() : std::vector<u8>();
}

/// Makes an image of hunks: text that repeats, noise, zeros, and the first hunk again.
std::vector<u8> mixed_image() {
    std::vector<u8> out(4 * 4096);
    std::mt19937 random(4);
    for (usize i = 0; i < 4096; ++i) {
        out[i] = static_cast<u8>("DeckCast"[i / 7 % 8]);
        out[4096 + i] = static_cast<u8>(random());
        out[3 * 4096 + i] = out[i];
    }
    return out;
}

/// Reads all bytes of a CHD file of a DVD.
std::vector<u8> read_all(const std::filesystem::path& file) {
    auto source = open_packed_source(file);
    if (!source.ok()) {
        ADD_FAILURE() << source.error().message;
        return {};
    }
    EXPECT_EQ(packed_info(*source.value())->format, PackedFormat::chd);
    std::vector<u8> out(static_cast<usize>(source.value()->block_count() * source.value()->block_size()));
    const auto r = source.value()->read(0, static_cast<u32>(source.value()->block_count()), out);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return out;
}

/// The bit reader gives fields across bytes, signed fields and long runs of zeros.
TEST(MsbBitReader, ReadsFields) {
    BitWriter out;
    out.bits(5, 3).bits(0xABCDE, 20).bits(0x3F, 6).bits(0, 130).bits(1, 1).bits(0x123456789AULL, 40);
    detail::MsbBitReader in(out.bytes());
    EXPECT_EQ(in.bits(3), 5U);
    EXPECT_EQ(in.bits(20), 0xABCDEU);
    EXPECT_EQ(in.signed_bits(6), -1);
    EXPECT_EQ(in.unary(), 130U);
    EXPECT_EQ(in.wide_bits(40), 0x123456789AULL);
    EXPECT_FALSE(in.overrun());
    EXPECT_EQ(in.bits(32), 0U);
    EXPECT_TRUE(in.overrun());
}

/// A file without compression.
TEST_F(Chd, ReadsAPlainFile) {
    ChdContents contents;
    contents.bytes = mixed_image();
    EXPECT_TRUE(read_all(write(test::make_chd(contents))) == contents.bytes);
}

/// Deflate hunks, a stored hunk and a hunk that refers to another one.
TEST_F(Chd, ReadsDeflateHunks) {
    ChdContents contents;
    contents.bytes = mixed_image();
    contents.codec = "zlib";
    contents.pack = [](const std::vector<u8>& hunk) { return deflate(hunk); };
    const auto bytes = test::make_chd(contents);
    EXPECT_LT(bytes.size(), contents.bytes.size());
    EXPECT_TRUE(read_all(write(bytes)) == contents.bytes);
    auto image = open_disc_image(write(bytes));
    ASSERT_TRUE(image.ok()) << image.error().message;
    ASSERT_EQ(image.value()->layout().tracks.size(), 1U);
    EXPECT_EQ(image.value()->layout().tracks[0].end, 8);
}

/// Huffman hunks where the bytes 0 and 1 have codes of 1 bit, and no other byte has a code.
TEST_F(Chd, ReadsHuffmanHunks) {
    ChdContents contents;
    contents.bytes.resize(3 * 4096);
    std::mt19937 random(6);
    for (u8& byte : contents.bytes) {
        byte = static_cast<u8>(random() & 1U);
    }
    contents.codec = "huff";
    contents.pack = [](const std::vector<u8>& hunk) {
        BitWriter out;
        // The small tree: symbol 0 (a run) has the code 1, symbol 1 (length 0) 00, and symbol 2 (length 1) 01.
        out.bits(1, 3).bits(0, 3).bits(2, 3).bits(2, 3).bits(7, 3);
        // Two lengths of 1, one of 0, and a run of 253 more zeros.
        out.bits(1, 2).bits(1, 2).bits(0, 2).bits(1, 1).bits(7, 3).bits(244, 8);
        for (const u8 byte : hunk) {
            out.bits(byte, 1);
        }
        return out.bytes();
    };
    EXPECT_TRUE(read_all(write(test::make_chd(contents))) == contents.bytes);
}

/// Each channel mode, the subframe types, and data after the last frame.
TEST(FlacFrame, DecodesAllChannelModes) {
    constexpr u32 kSamples = 200;
    std::vector<s32> left(kSamples);
    std::vector<s32> right(kSamples);
    for (u32 i = 0; i < kSamples; ++i) {
        left[i] = static_cast<s32>(20000 * std::sin(i * 0.05));
        right[i] = static_cast<s32>(-30000 * std::sin(i * 0.03)) + static_cast<s32>(i % 3);
    }
    std::vector<s32> side(kSamples);
    std::vector<s32> mid(kSamples);
    for (u32 i = 0; i < kSamples; ++i) {
        side[i] = left[i] - right[i];
        mid[i] = (left[i] + right[i]) >> 1;
    }
    BitWriter out;
    /// Ends a frame with a CRC that the decoder does not use.
    const auto end = [&out] { out.align().bits(0, 16); };
    flac_header(out, kSamples, 1);
    flac_fixed(out, left, 16);
    flac_fixed(out, right, 16);
    end();
    flac_header(out, kSamples, 8);
    flac_fixed(out, left, 16);
    flac_fixed(out, side, 17);
    end();
    flac_header(out, kSamples, 9);
    flac_fixed(out, side, 17);
    flac_fixed(out, right, 16);
    end();
    flac_header(out, kSamples, 10);
    flac_fixed(out, mid, 16);
    flac_fixed(out, side, 17);
    end();
    // A constant channel with 4 wasted bits, and a linear predictor of order 1 with the coefficient 1/2.
    flac_header(out, kSamples, 1);
    out.bits(0, 1).bits(0, 6).bits(1, 1).bits(1, 4).bits(100, 12);
    out.bits(0, 1).bits(32, 6).bits(0, 1).bits(1000, 16).bits(3, 4).bits(1, 5).bits(1, 4);
    flac_residual(out, std::vector<s32>(kSamples - 1, 3), 2);
    end();
    const usize used = out.bytes().size();
    out.bits(0x55AA, 16);

    std::vector<s16> got(usize{kSamples} * 2 * 5);
    const auto r = detail::decode_flac_frames(out.bytes(), got);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value(), used);
    for (usize frame = 0; frame < 4; ++frame) {
        for (usize i = 0; i < kSamples; ++i) {
            ASSERT_EQ(got[(frame * kSamples + i) * 2], left[i]) << frame << " " << i;
            ASSERT_EQ(got[(frame * kSamples + i) * 2 + 1], right[i]) << frame << " " << i;
        }
    }
    s32 last = 1000;
    for (usize i = 0; i < kSamples; ++i) {
        ASSERT_EQ(got[(4 * kSamples + i) * 2], 1600);
        ASSERT_EQ(got[(4 * kSamples + i) * 2 + 1], last);
        last = last / 2 + 3;
    }
    EXPECT_FALSE(detail::decode_flac_frames(std::span<const u8>(out.bytes()).first(300), got).ok());
}

/// A CD with a data track and a sound track: the parity is not in the file, and the sound has the other byte order.
TEST_F(Chd, ReadsTheTracksOfACd) {
    constexpr usize kFrame = kRawSectorBytes + kSubchannelBytes;
    // Track 1 has 5 sectors and 3 frames of padding. Track 2 has a pregap of 2 sectors that the file has.
    std::vector<u8> image(16 * kFrame);
    std::vector<std::vector<u8>> sectors;
    for (s32 i = 0; i < 5; ++i) {
        std::vector<u8> user(kUserSectorBytes, static_cast<u8>(i + 1));
        std::vector<u8> raw(kRawSectorBytes);
        encode_mode1_sector(static_cast<u32>(i), std::span<const u8, kUserSectorBytes>(user),
                            std::span<u8, kRawSectorBytes>(raw));
        std::copy(raw.begin(), raw.end(), image.begin() + static_cast<std::ptrdiff_t>(static_cast<usize>(i) * kFrame));
        sectors.push_back(raw);
    }
    for (usize i = 8; i < 13; ++i) {
        for (usize b = 0; b < kRawSectorBytes; ++b) {
            image[i * kFrame + b] = static_cast<u8>(b % 2 == 0 ? i : 0x80);
        }
    }
    ChdContents contents;
    contents.bytes = image;
    contents.hunk_bytes = 8 * kFrame;
    contents.unit_bytes = kFrame;
    contents.codec = "cdzl";
    contents.metadata = {
        {"CHT2", "TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:5 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"},
        {"CHT2", "TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:5 PREGAP:2 PGTYPE:VAUDIO PGSUB:NONE POSTGAP:0"}};
    contents.pack = [](const std::vector<u8>& hunk) {
        std::vector<u8> data;
        std::vector<u8> sub;
        u8 flags = 0;
        for (usize f = 0; f < 8; ++f) {
            const auto frame = std::span<const u8>(hunk).subspan(f * kFrame, kFrame);
            std::vector<u8> sector(frame.begin(), frame.begin() + kRawSectorBytes);
            if (sector[1] == 0xFF) {
                flags = static_cast<u8>(flags | 1U << f);
                std::fill_n(sector.begin(), 12, u8{0});
                std::fill(sector.begin() + 2076, sector.end(), u8{0});
            }
            data.insert(data.end(), sector.begin(), sector.end());
            sub.insert(sub.end(), frame.begin() + kRawSectorBytes, frame.end());
        }
        const auto a = deflate(data);
        const auto b = deflate(sub);
        std::vector<u8> out{flags, static_cast<u8>(a.size() >> 8U), static_cast<u8>(a.size())};
        out.insert(out.end(), a.begin(), a.end());
        out.insert(out.end(), b.begin(), b.end());
        return out;
    };
    const auto& file = write(test::make_chd(contents));
    EXPECT_FALSE(open_packed_source(file).ok());
    auto opened = open_disc_image(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& disc = *opened.value();
    ASSERT_EQ(disc.layout().tracks.size(), 2U);
    EXPECT_EQ(disc.layout().tracks[1].pregap, 5);
    EXPECT_EQ(disc.layout().tracks[1].start, 7);
    EXPECT_EQ(disc.layout().tracks[1].end, 10);
    std::vector<u8> raw(kRawSectorBytes);
    for (s32 i = 0; i < 5; ++i) {
        ASSERT_TRUE(disc.read_raw(i, 1, raw).ok());
        EXPECT_TRUE(raw == sectors[static_cast<usize>(i)]) << i;
    }
    ASSERT_TRUE(disc.read_raw(7, 1, raw).ok());
    EXPECT_EQ(raw[0], 0x80);
    EXPECT_EQ(raw[1], 10);
}

/// The padding of a GD-ROM track is not a part of the track, and the second session starts at sector 45000.
TEST_F(Chd, ReadsTheTracksOfAGdRom) {
    ChdContents contents;
    contents.unit_bytes = kRawSectorBytes + kSubchannelBytes;
    contents.hunk_bytes = contents.unit_bytes * 8;
    // Only the first hunk and the layout are of interest: the map of a plain file can have hunks without data.
    contents.bytes.resize(contents.hunk_bytes);
    contents.metadata = {
        {"CHGD", "TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:600 PAD:150 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"},
        {"CHGD", "TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:44400 PAD:44000 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"},
        {"CHGD", "TRACK:3 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:700 PAD:0 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"}};
    auto opened = open_disc_image(write(test::make_chd(contents)));
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    const auto& layout = opened.value()->layout();
    ASSERT_EQ(layout.sessions.size(), 2U);
    ASSERT_EQ(layout.tracks.size(), 3U);
    EXPECT_EQ(layout.sessions[0].leadout, 1000);
    EXPECT_EQ(layout.tracks[0].end, 450);
    EXPECT_EQ(layout.tracks[1].pregap, 450);
    EXPECT_EQ(layout.tracks[1].start, 600);
    EXPECT_EQ(layout.tracks[2].pregap, 45000);
    EXPECT_EQ(layout.tracks[2].start, 45000);
    EXPECT_EQ(layout.tracks[2].session, 2);
}

/// A file with a parent and an older version tell why they do not open.
TEST_F(Chd, RefusesParentFilesAndOldVersions) {
    ChdContents contents;
    contents.bytes = mixed_image();
    auto bytes = test::make_chd(contents);
    bytes[110] = 1;
    EXPECT_EQ(open_packed_source(write(bytes)).error().code, ErrorCode::unsupported);
    bytes[110] = 0;
    bytes[15] = 4;
    EXPECT_EQ(open_packed_source(write(bytes)).error().code, ErrorCode::unsupported);
}

/// Files with random damage give errors, but no crash. The CRC finds damage in a hunk.
TEST_F(Chd, SurvivesDamage) {
    ChdContents contents;
    contents.bytes = mixed_image();
    contents.codec = "zlib";
    contents.pack = [](const std::vector<u8>& hunk) { return deflate(hunk); };
    const auto good = test::make_chd(contents);
    std::mt19937 random(8);
    std::vector<u8> out(contents.bytes.size());
    for (int round = 0; round < 300; ++round) {
        auto bad = good;
        // The header and the map at the end have the facts that a reader must check.
        for (int i = 0; i < 3; ++i) {
            const usize at = random() % 2 == 0 ? 12 + random() % 112 : bad.size() - 1 - random() % 60;
            bad[at] = static_cast<u8>(random());
        }
        auto source = open_packed_source(write(bad));
        if (source.ok()) {
            (void)source.value()->read(0, 4, std::span<u8>(out).first(usize{source.value()->block_size()} * 4));
        }
    }
    auto bad = good;
    bad[4096 + 300] ^= 1U;
    auto source = open_packed_source(write(bad));
    ASSERT_TRUE(source.ok());
    EXPECT_FALSE(source.value()->read(0, 8, out).ok());
}

}  // namespace
}  // namespace dc::fs
