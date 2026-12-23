// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "synthetic_mpeg.hpp"

#include <deckcast/vcd/mpeg_stream.hpp>

#include <gtest/gtest.h>

namespace dc::vcd {
namespace {

using synthetic::make_stream;
using synthetic::StreamOptions;
using synthetic::TempFolder;

/// Gives the texts of the problems of a level.
usize count(const std::vector<Problem>& problems, Problem::Level level) {
    return static_cast<usize>(
        std::count_if(problems.begin(), problems.end(), [&](const Problem& p) { return p.level == level; }));
}

/// The facts, the kinds and the access points of a Video CD stream, which agrees with the standard.
TEST(PackFile, VideoCdFacts) {
    const TempFolder folder("dc_vcd_facts");
    const auto bytes = make_stream();
    auto file = PackFile::open(folder.file("a.mpg", bytes));
    ASSERT_TRUE(file.ok()) << file.error().message;
    const StreamFacts& facts = file.value().facts();
    EXPECT_EQ(file.value().packs(), 180U);
    EXPECT_FALSE(facts.mpeg2);
    EXPECT_EQ(facts.picture, PictureKind::motion);
    EXPECT_EQ(facts.width, 352U);
    EXPECT_EQ(facts.height, 240U);
    EXPECT_NEAR(facts.frames_per_second, 29.97, 0.01);
    EXPECT_EQ(facts.pictures, 60U);
    EXPECT_EQ(facts.video_bits_per_second, 1150000U);
    EXPECT_EQ(facts.mux_bytes_per_second, 176400U);
    EXPECT_EQ(facts.system(), VideoSystem::ntsc);
    EXPECT_NEAR(static_cast<f64>(facts.duration), 60 * 3003, 2);
    ASSERT_EQ(facts.audio.size(), 1U);
    EXPECT_EQ(facts.audio[0].layer, 2);
    EXPECT_EQ(facts.audio[0].rate, 44100U);
    EXPECT_EQ(facts.audio[0].bits_per_second, 224000U);
    EXPECT_EQ(facts.audio[0].mode, AudioMode::stereo);
    ASSERT_EQ(facts.access_points.size(), 4U);
    EXPECT_EQ(facts.access_points[1].pack, 45U);
    EXPECT_EQ(facts.access_points[1].time, 15 * 3003);
    EXPECT_EQ(facts.nearest_access_point(0), 0U);
    EXPECT_EQ(facts.nearest_access_point(8 * 3003), 1U);
    EXPECT_EQ(facts.nearest_access_point(7 * 3003), 0U);
    EXPECT_EQ(facts.nearest_access_point(1000 * 3003), 3U);
    EXPECT_EQ(file.value().kind(0), PackKind::video);
    EXPECT_EQ(file.value().kind(2), PackKind::audio);
    EXPECT_TRUE(check_stream(facts, DiscKind::video_cd, StreamUse::track).empty());
    // A Super Video CD needs another stream.
    EXPECT_GE(count(check_stream(facts, DiscKind::super_video_cd, StreamUse::track), Problem::Level::error), 2U);

    std::vector<u8> read(2 * kPackBytes);
    ASSERT_TRUE(file.value().read(44, read).ok());
    EXPECT_TRUE(std::equal(read.begin(), read.end(), bytes.begin() + 44 * static_cast<ssize>(kPackBytes)));
    EXPECT_FALSE(file.value().read(179, read).ok());
}

/// Packs of 2048 bytes get zeros, and the zero sectors that some multiplexers write are empty packs.
TEST(PackFile, ShortAndEmptyPacks) {
    const TempFolder folder("dc_vcd_short");
    StreamOptions options;
    options.pack_bytes = 2048;
    options.groups = 1;
    auto file = PackFile::open(folder.file("short.mpg", make_stream(options)));
    ASSERT_TRUE(file.ok()) << file.error().message;
    EXPECT_EQ(file.value().packs(), 45U);
    EXPECT_EQ(file.value().facts().largest_pack, 2048U);
    std::vector<u8> pack(kPackBytes, 1);
    ASSERT_TRUE(file.value().read(3, pack).ok());
    EXPECT_EQ(pack[2047], 0xAA);
    EXPECT_EQ(pack[2048], 0);
    EXPECT_EQ(pack.back(), 0);

    options.pack_bytes = kPackBytes;
    auto bytes = make_stream(options);
    bytes.insert(bytes.begin() + 3 * static_cast<ssize>(kPackBytes), 2 * kPackBytes, u8{0});
    auto padded = PackFile::open(folder.file("zeros.mpg", bytes));
    ASSERT_TRUE(padded.ok()) << padded.error().message;
    EXPECT_EQ(padded.value().packs(), 47U);
    EXPECT_EQ(padded.value().kind(3), PackKind::empty);
    EXPECT_EQ(padded.value().kind(4), PackKind::empty);
    EXPECT_EQ(padded.value().kind(5), PackKind::video);
}

/// The .DAT copy of a track: a RIFF header, raw sectors and the margins.
TEST(PackFile, RiffCopyOfATrack) {
    const TempFolder folder("dc_vcd_riff");
    StreamOptions options;
    options.groups = 1;
    const auto stream = make_stream(options);
    std::vector<u8> riff(44, 0);
    std::copy_n("RIFF", 4, riff.begin());
    std::copy_n("CDXAfmt ", 8, riff.begin() + 8);
    /// Adds a raw sector.
    const auto add = [&](std::span<const u8> user) {
        riff.resize(riff.size() + 24, 0x55);
        riff.insert(riff.end(), user.begin(), user.end());
        riff.resize(riff.size() + 4, 0);
    };
    const std::vector<u8> zeros(kPackBytes, 0);
    add(zeros);
    add(zeros);
    for (usize at = 0; at < stream.size(); at += kPackBytes) {
        add(std::span<const u8>(stream).subspan(at, kPackBytes));
    }
    add(zeros);
    auto file = PackFile::open(folder.file("AVSEQ01.DAT", riff));
    ASSERT_TRUE(file.ok()) << file.error().message;
    ASSERT_EQ(file.value().packs(), 45U);
    std::vector<u8> read(stream.size());
    ASSERT_TRUE(file.value().read(0, read).ok());
    EXPECT_EQ(read, stream);
    EXPECT_EQ(file.value().facts().access_points.size(), 1U);
}

/// Headers and scan blocks that start in one pack and end in the next pack.
TEST(PackFile, HeadersInTwoPacks) {
    const TempFolder folder("dc_vcd_split");
    StreamOptions options;
    options.mpeg2 = true;
    options.width = 480;
    options.height = 480;
    options.scan = true;
    const auto headers = synthetic::picture_headers(options, 0);
    const usize head = 14 + 6 + 3;  // The pack header and the packet header.
    for (usize cut = 1; cut < headers.size(); ++cut) {
        // The first pack ends after `cut` bytes of the headers.
        std::vector<u8> first(kPackBytes - head - cut, 0xAA);
        first.insert(first.end(), headers.begin(), headers.begin() + static_cast<ssize>(cut));
        std::vector<u8> bytes;
        synthetic::put_pack(bytes, options, 0xE0, first, -1);
        synthetic::put_pack(bytes, options, 0xE0, std::span<const u8>(headers).subspan(cut), -1);
        auto file = PackFile::open(folder.file("cut.mpg", bytes));
        ASSERT_TRUE(file.ok()) << file.error().message;
        const StreamFacts& facts = file.value().facts();
        EXPECT_EQ(facts.pictures, 1U) << cut;
        EXPECT_EQ(facts.width, 480U) << cut;
        // The sequence header, its extension and the group header have 30 bytes; the picture header starts after them.
        EXPECT_EQ(facts.access_points.size(), cut > 30 ? 1U : 0U) << cut;
        u32 total = 0;
        for (const ScanField& field : facts.scan_fields) {
            total += field.count;
        }
        EXPECT_EQ(total, cut > 30 ? 12U : 0U) << cut;
    }
}

/// Stills, and the size of the high-resolution picture.
TEST(PackFile, Stills) {
    const TempFolder folder("dc_vcd_stills");
    StreamOptions options;
    options.video_id = 0xE1;
    options.groups = 1;
    options.sound = false;
    const auto low = make_stream(options);
    options.video_id = 0xE2;
    options.width = 704;
    options.height = 480;
    auto both = make_stream(options);
    both.insert(both.end(), low.begin(), low.end());
    auto still = PackFile::open(folder.file("low.mpg", low));
    ASSERT_TRUE(still.ok());
    EXPECT_EQ(still.value().facts().picture, PictureKind::still);
    EXPECT_EQ(still.value().facts().duration, 0);
    EXPECT_TRUE(check_stream(still.value().facts(), DiscKind::video_cd, StreamUse::segment).empty());
    EXPECT_EQ(count(check_stream(still.value().facts(), DiscKind::video_cd, StreamUse::track), Problem::Level::error),
              1U);
    auto high = PackFile::open(folder.file("high.mpg", both));
    ASSERT_TRUE(high.ok());
    EXPECT_EQ(high.value().facts().picture, PictureKind::still_high);
    EXPECT_EQ(high.value().facts().width, 704U);
    EXPECT_EQ(high.value().kind(0), PackKind::still_high);
    EXPECT_EQ(high.value().kind(high.value().packs() - 1), PackKind::still);
    EXPECT_TRUE(check_stream(high.value().facts(), DiscKind::video_cd, StreamUse::segment).empty());
}

/// Files that are not usable give an error, not a bad index.
TEST(PackFile, BadFiles) {
    const TempFolder folder("dc_vcd_bad");
    EXPECT_EQ(PackFile::open("/not/there.mpg").error().code, ErrorCode::not_found);
    EXPECT_EQ(PackFile::open(folder.file("text", std::vector<u8>(5000, 'x'))).error().code, ErrorCode::parse);
    EXPECT_EQ(PackFile::open(folder.file("empty", {})).error().code, ErrorCode::parse);
    EXPECT_EQ(PackFile::open(folder.file("zeros", std::vector<u8>(5000, 0))).error().code, ErrorCode::parse);
    StreamOptions options;
    options.groups = 1;
    options.pack_bytes = 4096;
    EXPECT_EQ(PackFile::open(folder.file("large.mpg", make_stream(options))).error().code, ErrorCode::unsupported);
    options.pack_bytes = kPackBytes;
    auto bytes = make_stream(options);
    auto cut = bytes;
    cut.resize(cut.size() - 100);
    EXPECT_EQ(PackFile::open(folder.file("cut.mpg", cut)).error().code, ErrorCode::parse);
    bytes[10 * kPackBytes] = 0x77;
    EXPECT_EQ(PackFile::open(folder.file("damaged.mpg", bytes)).error().code, ErrorCode::parse);
    // Any cut of a pack must stay inside the bytes.
    for (usize size = 1; size < 80; ++size) {
        const auto file = folder.file("tiny.mpg", std::span<const u8>(cut).first(size));
        EXPECT_FALSE(PackFile::open(file).ok()) << size;
    }
}

/// A stop from another thread ends the scan.
TEST(PackFile, Cancel) {
    const TempFolder folder("dc_vcd_cancel");
    StreamOptions options;
    options.groups = 20;
    const std::atomic<bool> cancel{true};
    OpenOptions open;
    open.cancel = &cancel;
    EXPECT_EQ(PackFile::open(folder.file("a.mpg", make_stream(options)), open).error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::vcd
