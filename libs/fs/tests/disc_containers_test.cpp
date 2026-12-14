// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_containers.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives the path of a clean-room vector (tests/disc_containers, see its README.md).
std::filesystem::path vector(const std::string& name) {
    return std::filesystem::path(DC_DISC_CONTAINER_VECTORS) / name;
}

/// Gives the bytes of a text of hexadecimal digits.
std::vector<u8> hex(const std::string& text) {
    std::vector<u8> out;
    for (usize i = 0; i + 1 < text.size(); i += 2) {
        out.push_back(static_cast<u8>(std::stoul(text.substr(i, 2), nullptr, 16)));
    }
    return out;
}

/// Tells if the raw sector of an LBA starts with the bytes of a hexadecimal text.
void expect_sector(DiscImage& image, s32 lba, const std::string& first_bytes) {
    std::vector<u8> raw(2352);
    const auto r = image.read_raw(lba, 1, raw);
    ASSERT_TRUE(r) << r.error().message;
    const auto want = hex(first_bytes);
    EXPECT_TRUE(std::equal(want.begin(), want.end(), raw.begin())) << "LBA " << lba;
}

/// The expected start, end and stored first sector of a track.
struct Expected {
    int session;     ///< The session.
    TrackMode mode;  ///< The mode.
    s32 pregap;      ///< The first stored sector (the start without a stored pregap).
    s32 start;       ///< The LBA of index 1.
    s32 length;      ///< The sectors from index 1.
};

/// Compares the tracks of a layout with the expected tracks.
void expect_tracks(const DiscLayout& l, const std::vector<Expected>& want) {
    ASSERT_EQ(l.tracks.size(), want.size());
    for (usize i = 0; i < want.size(); ++i) {
        const auto& t = l.tracks[i];
        EXPECT_EQ(t.number, static_cast<int>(i) + 1);
        EXPECT_EQ(t.session, want[i].session) << "track " << t.number;
        EXPECT_EQ(t.mode, want[i].mode) << "track " << t.number;
        EXPECT_EQ(t.pregap, want[i].pregap) << "track " << t.number;
        EXPECT_EQ(t.start, want[i].start) << "track " << t.number;
        EXPECT_EQ(t.end - t.start, want[i].length) << "track " << t.number;
    }
}

/// c2d_v1: two tracks; track 2 has a stored pregap of 5 sectors and an index 2.
TEST(WinOnCd, ReadsTheTrackBlocks) {
    EXPECT_EQ(detect_image_format(vector("c2d_v1.c2d")), ImageFormat::winoncd);
    auto image = open_disc_image(vector("c2d_v1.c2d"));
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    EXPECT_FALSE(img.layout().estimated);
    expect_tracks(img.layout(), {{1, TrackMode::mode1, 0, 0, 10}, {1, TrackMode::audio, 10, 15, 12}});
    ASSERT_EQ(img.layout().tracks[1].indexes.size(), 1U);
    EXPECT_EQ(img.layout().tracks[1].indexes[0], 21);
    expect_sector(img, 3, "00ffffffffffffffffffff000002030104040404");
    expect_sector(img, 12, "4040404040404040404040404040404040404040");
    expect_sector(img, 24, "4444444444444444444444444444444444444444");
}

/// c2d_v2_compressed: the compression flag is set, so the reader stops.
TEST(WinOnCd, RefusesCompressedData) {
    auto image = open_winoncd(vector("c2d_v2_compressed.c2d"));
    ASSERT_FALSE(image);
    EXPECT_EQ(image.error().code, ErrorCode::unsupported);
}

/// bw6_v1: two sessions in two data files, 2448-byte sectors with the Q channel in track 1, and a stored pregap of
/// 150 sectors in session 2.
TEST(BlindWrite, ReadsTwoSessionsAndTwoDataFiles) {
    auto image = open_disc_image(vector("bw6.b6t"));
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    const auto& l = img.layout();
    EXPECT_FALSE(l.estimated);
    expect_tracks(l, {{1, TrackMode::mode1, 0, 0, 20},
                      {1, TrackMode::audio, 20, 20, 10},
                      {1, TrackMode::audio, 30, 30, 8},
                      {2, TrackMode::mode1, 11288, 11438, 12}});
    ASSERT_EQ(l.sessions.size(), 2U);
    EXPECT_EQ(l.sessions[0].leadout, 38);
    EXPECT_EQ(l.sessions[1].leadout, 11450);
    EXPECT_EQ(img.files().size(), 2U);
    expect_sector(img, 5, "00ffffffffffffffffffff000002050106060606");
    expect_sector(img, 25, "2222222222222222222222222222222222222222");
    expect_sector(img, 31, "3333333333333333333333333333333333333333");
    expect_sector(img, 11300, "00ffffffffffffffffffff000232500165656565");
    expect_sector(img, 11440, "00ffffffffffffffffffff000234400129292929");
    std::vector<u8> sub(kSubchannelBytes);
    ASSERT_TRUE(img.read_subchannel(5, 1, sub));
    const auto q = hex("410101000005000002055bc0");
    EXPECT_TRUE(std::equal(q.begin(), q.end(), sub.begin() + 12));
}

/// On a file system without case, the descriptor names one data file in two cases: it is one file of the image. A
/// symbolic link with the other case makes the same on any file system.
TEST(BlindWrite, KeepsOneFileForTwoCasesOfItsName) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_bw_case";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    for (const char* name : {"bw6.b6t", "bw6.b6i", "bw6-01.b6i"}) {
        std::filesystem::copy_file(vector(name), folder / name);
    }
    std::error_code error;
    std::filesystem::create_symlink("bw6-01.b6i", folder / "BW6-01.B6I", error);
    if (error) {
        std::filesystem::remove_all(folder);
        GTEST_SKIP() << "This file system has no case or no symbolic links: " << error.message();
    }
    {
        auto image = open_blindwrite(folder / "bw6.b6t");
        ASSERT_TRUE(image) << image.error().message;
        EXPECT_EQ(image.value()->files().size(), 2U);
    }
    std::filesystem::remove_all(folder);
}

/// A data file of a BlindWrite image opens through the descriptor of the same name.
TEST(BlindWrite, OpensTheDescriptorOfADataFile) {
    auto image = open_disc_image(vector("bw6.b6i"));
    ASSERT_TRUE(image) << image.error().message;
    EXPECT_EQ(image.value()->layout().tracks.size(), 4U);
}

/// bw5_v1: an ASCII name and a block without a byte length; the sector size (2048) comes from the data file.
TEST(BlindWrite, FindsTheSectorSizeFromTheDataFile) {
    auto image = open_disc_image(vector("bw5.b5t"));
    ASSERT_TRUE(image) << image.error().message;
    auto& img = *image.value();
    expect_tracks(img.layout(), {{1, TrackMode::mode1, 0, 0, 30}});
    EXPECT_EQ(img.extents().front().sector_bytes, kUserSectorBytes);
    auto source = img.track_source(0);
    ASSERT_TRUE(source);
    std::vector<u8> block(kUserSectorBytes);
    ASSERT_TRUE(source.value()->read(7, 1, block));
    EXPECT_EQ(block[0], 8);
    EXPECT_EQ(block[2047], 8);
}

}  // namespace
}  // namespace dc::fs
