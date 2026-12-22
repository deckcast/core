// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/sacd.hpp>

#include "sacd_image.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace dc::fs {
namespace {

using test::build_sacd;
using test::SacdTestDisc;
using test::SacdTestTrack;
using test::test_dsd_byte;

/// Gives a stereo disc with two tracks of 75 and 150 frames.
SacdTestDisc two_tracks() {
    SacdTestDisc d;
    d.tracks = {SacdTestTrack{75, "Opening", "Sydney", "ZZDUB2600001"},
                SacdTestTrack{150, "Caf\xE9", "The DeckCast Band", "ZZDUB2600002", {100, 180}}};
    return d;
}

/// Makes a memory source for an image with the stored sector size of the test disc.
MemorySource source_for(const SacdTestDisc& d) {
    return MemorySource(build_sacd(d), d.stored_sector);
}

/// Makes DST frames that hold plain DSD: a byte of 0, then the test bytes interleaved by channel.
std::vector<std::vector<u8>> plain_dst_frames(u32 count, u32 channels) {
    std::vector<std::vector<u8>> frames(count, std::vector<u8>{0x00});
    for (u32 f = 0; f < count; ++f) {
        for (u32 k = 0; k < kSacdFrameBytes; ++k) {
            for (u32 c = 0; c < channels; ++c) {
                frames[f].push_back(test_dsd_byte(f, k, c));
            }
        }
    }
    return frames;
}

/// Checks that a DSD track holds the test bytes of its frames.
void expect_track_bytes(const formats::DsdAudio& audio, u32 first_frame, u32 frames, u32 channels) {
    ASSERT_EQ(audio.channels.size(), channels);
    EXPECT_EQ(audio.sample_rate, 2'822'400U);
    EXPECT_EQ(audio.samples, static_cast<u64>(frames) * kSacdFrameBytes * 8);
    for (u32 c = 0; c < channels; ++c) {
        ASSERT_EQ(audio.channels[c].size(), static_cast<usize>(frames) * kSacdFrameBytes);
        for (u32 f = 0; f < frames; ++f) {
            for (u32 k = 0; k < kSacdFrameBytes; ++k) {
                const u8 got = audio.channels[c][static_cast<usize>(f) * kSacdFrameBytes + k];
                if (got != test_dsd_byte(first_frame + f, k, c)) {
                    FAIL() << "channel " << c << " frame " << f << " byte " << k;
                }
            }
        }
    }
}

/// Reads the master TOC, the disc text and the area of a stereo image.
TEST(Sacd, ReadsDiscAndAreaFacts) {
    const SacdTestDisc d = two_tracks();
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const SacdDisc& s = disc.value();
    EXPECT_EQ(s.stored_sector_size, 2048U);
    EXPECT_EQ(s.version_major, 1);
    EXPECT_EQ(s.version_minor, 20);
    EXPECT_EQ(s.set_size, 1);
    EXPECT_EQ(s.sequence, 1);
    EXPECT_EQ(s.album_catalog, "DC0001");
    EXPECT_EQ(s.disc_catalog, "DC0001");
    EXPECT_EQ(s.album_genres[0].table, 1);
    EXPECT_EQ(s.album_genres[0].index, 14);
    EXPECT_FALSE(s.hybrid);
    EXPECT_EQ(s.year, 2026);
    EXPECT_EQ(s.month, 12);
    EXPECT_EQ(s.day, 12);
    EXPECT_EQ(s.language, "en");
    EXPECT_EQ(s.charset, 2);
    EXPECT_EQ(s.album.title, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_EQ(s.album.artist, "The DeckCast Band");
    EXPECT_EQ(s.disc.title, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_TRUE(s.disc.artist.empty());
    EXPECT_FALSE(s.multichannel.has_value());
    ASSERT_TRUE(s.stereo.has_value());

    const SacdArea& a = *s.stereo;
    EXPECT_FALSE(a.multichannel);
    EXPECT_EQ(a.toc_lsn, 544U);
    EXPECT_EQ(a.toc_sectors, 9U);
    EXPECT_EQ(a.sample_rate, 2'822'400U);
    EXPECT_EQ(a.format, SacdFrameFormat::dsd_3_in_14);
    EXPECT_EQ(a.channels, 2U);
    EXPECT_EQ(a.speaker_config, 0);
    EXPECT_EQ(a.max_byte_rate, 705'600U);
    EXPECT_EQ(a.play_frames, 225U);
    EXPECT_EQ(a.first_lsn, 553U);
    EXPECT_EQ(a.frame_bytes(), 9408U);
    EXPECT_EQ(a.description, "Stereo");
    ASSERT_EQ(a.tracks.size(), 2U);
    EXPECT_EQ(a.tracks[0].number, 1U);
    EXPECT_EQ(a.tracks[0].start_frame, 0U);
    EXPECT_EQ(a.tracks[0].frames, 75U);
    EXPECT_EQ(a.tracks[0].start_lsn, 553U);
    EXPECT_TRUE(a.tracks[0].indexes.empty());
    EXPECT_EQ(a.tracks[0].isrc, "ZZDUB2600001");
    EXPECT_EQ(a.tracks[0].genre.table, 1);
    EXPECT_EQ(a.tracks[0].genre.index, 14);
    EXPECT_EQ(a.tracks[0].text.title, "Opening");
    EXPECT_EQ(a.tracks[0].text.performer, "Sydney");
    EXPECT_EQ(a.tracks[1].number, 2U);
    EXPECT_EQ(a.tracks[1].start_frame, 75U);
    EXPECT_EQ(a.tracks[1].frames, 150U);
    EXPECT_GT(a.tracks[1].start_lsn, a.tracks[0].start_lsn);
    EXPECT_EQ(a.tracks[1].indexes, (std::vector<u32>{100, 180}));
    EXPECT_EQ(a.tracks[1].isrc, "ZZDUB2600002");
    EXPECT_EQ(a.tracks[1].text.title, "Caf\xC3\xA9");
    EXPECT_EQ(a.tracks[1].text.performer, "The DeckCast Band");
}

/// Reads an area TOC with its lists in another order, as in the images of some other programs.
TEST(Sacd, ReadsListsInAnyOrder) {
    std::vector<u8> img = build_sacd(two_tracks());
    // Move the track lists and the ISRC list after the track text and the index list.
    const auto sector = [&](u32 lsn) { return img.begin() + static_cast<std::ptrdiff_t>(lsn) * 2048; };
    std::rotate(sector(545), sector(549), sector(553));
    MemorySource src(std::move(img), 2048);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const SacdTrack& t = disc.value().stereo->tracks.at(1);
    EXPECT_EQ(t.start_frame, 75U);
    EXPECT_EQ(t.isrc, "ZZDUB2600002");
    EXPECT_EQ(t.text.title, "Caf\xC3\xA9");
    EXPECT_EQ(t.indexes, (std::vector<u32>{100, 180}));
}

/// Reads a disc of version 2, and refuses a version that the reader does not know.
TEST(Sacd, ReadsVersionTwo) {
    SacdTestDisc d = two_tracks();
    d.version = 2;
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    EXPECT_EQ(disc.value().version_major, 2);
    EXPECT_EQ(disc.value().stereo->tracks.size(), 2U);
    d.version = 3;
    MemorySource next = source_for(d);
    EXPECT_EQ(read_sacd(next).error().code, ErrorCode::unsupported);
}

/// Reads each track of a plain stereo area byte for byte.
TEST(Sacd, ReadsPlainStereoTracks) {
    const SacdTestDisc d = two_tracks();
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok());
    const SacdArea& a = *disc.value().stereo;
    for (const SacdTrack& t : a.tracks) {
        auto audio = read_sacd_track(src, disc.value(), a, t);
        ASSERT_TRUE(audio.ok()) << audio.error().message;
        expect_track_bytes(audio.value(), t.start_frame, t.frames, 2);
        EXPECT_EQ(audio.value().channel_ids, (std::vector<std::string>{"SLFT", "SRGT"}));
    }
}

/// Reads an image with raw 2064-byte sectors.
TEST(Sacd, ReadsRawSectors) {
    SacdTestDisc d = two_tracks();
    d.stored_sector = 2064;
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    EXPECT_EQ(disc.value().stored_sector_size, 2064U);
    const SacdArea& a = *disc.value().stereo;
    EXPECT_EQ(a.tracks[1].text.title, "Caf\xC3\xA9");
    auto audio = read_sacd_track(src, disc.value(), a, a.tracks[1]);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    expect_track_bytes(audio.value(), 75, 150, 2);
}

/// Reads a six-channel area in the multi-channel slot.
TEST(Sacd, ReadsMultichannelArea) {
    SacdTestDisc d;
    d.channels = 6;
    d.multichannel = true;
    d.dst = true;
    d.dst_frames = plain_dst_frames(22, 6);
    d.area_description = "5.1";
    d.tracks = {SacdTestTrack{10, "One", "", ""}, SacdTestTrack{12, "Two", "", ""}};
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    EXPECT_FALSE(disc.value().stereo.has_value());
    ASSERT_TRUE(disc.value().multichannel.has_value());
    const SacdArea& a = *disc.value().multichannel;
    EXPECT_TRUE(a.multichannel);
    EXPECT_EQ(a.channels, 6U);
    EXPECT_EQ(a.speaker_config, 4);
    EXPECT_EQ(a.description, "5.1");
    EXPECT_TRUE(a.tracks[0].isrc.empty());
    auto audio = read_sacd_track(src, disc.value(), a, a.tracks[1]);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    expect_track_bytes(audio.value(), 10, 12, 6);
    EXPECT_TRUE(audio.value().channel_ids.empty());
}

/// Selects frames from the middle of an area by their time codes.
TEST(Sacd, SelectsFramesByTimeCode) {
    const SacdTestDisc d = two_tracks();
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok());
    const SacdArea& a = *disc.value().stereo;
    auto frames = read_sacd_frames(src, disc.value(), a, 100, 10);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 10U);
    for (u32 i = 0; i < 10; ++i) {
        const SacdFrame& f = frames.value()[i];
        EXPECT_EQ(f.time, 100 + i);
        EXPECT_FALSE(f.dst);
        ASSERT_EQ(f.bytes.size(), 9408U);
        EXPECT_EQ(f.bytes[0], test_dsd_byte(100 + i, 0, 0));
        EXPECT_EQ(f.bytes[9407], test_dsd_byte(100 + i, 4703, 1));
    }
    // A range past the end gives the frames that exist.
    auto tail = read_sacd_frames(src, disc.value(), a, 220, 50);
    ASSERT_TRUE(tail.ok());
    EXPECT_EQ(tail.value().size(), 5U);
}

/// Gives DST frames of different sizes. A frame whose first bit is 1 is DST-coded.
std::vector<std::vector<u8>> coded_frames(u32 count) {
    std::vector<std::vector<u8>> frames;
    for (u32 f = 0; f < count; ++f) {
        std::vector<u8> v(200 + (f * 977U) % 5000U);
        for (usize i = 0; i < v.size(); ++i) {
            v[i] = static_cast<u8>(f * 13U + i);
        }
        v[0] = static_cast<u8>(0x80U | f);
        frames.push_back(std::move(v));
    }
    return frames;
}

/// Gives the DST frames back as the image holds them, and refuses to read DST-coded audio as DSD.
TEST(Sacd, ReadsDstFrames) {
    SacdTestDisc d;
    d.dst = true;
    d.tracks = {SacdTestTrack{20, "A", "", ""}, SacdTestTrack{20, "B", "", ""}};
    d.dst_frames = coded_frames(40);
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const SacdArea& a = *disc.value().stereo;
    EXPECT_EQ(a.format, SacdFrameFormat::dst);
    EXPECT_EQ(a.access_step, 10U);
    ASSERT_EQ(a.access_lsns.size(), 4U);
    EXPECT_EQ(a.access_lsns[0], a.first_lsn);
    EXPECT_EQ(a.access_lsns[2], a.tracks[1].start_lsn);
    // A start in the middle of a track uses the access list. The frames before the start are not given.
    auto middle = read_sacd_frames(src, disc.value(), a, 33, 3);
    ASSERT_TRUE(middle.ok());
    ASSERT_EQ(middle.value().size(), 3U);
    EXPECT_EQ(middle.value().front().bytes, d.dst_frames[33]);
    auto frames = read_sacd_frames(src, disc.value(), a, 0, 40);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 40U);
    for (u32 f = 0; f < 40; ++f) {
        EXPECT_EQ(frames.value()[f].time, f);
        EXPECT_TRUE(frames.value()[f].dst);
        EXPECT_EQ(frames.value()[f].bytes, d.dst_frames[f]) << "frame " << f;
    }
    auto second = read_sacd_frames(src, disc.value(), a, a.tracks[1].start_frame, a.tracks[1].frames);
    ASSERT_TRUE(second.ok());
    ASSERT_EQ(second.value().size(), 20U);
    EXPECT_EQ(second.value().front().bytes, d.dst_frames[20]);
    auto audio = read_sacd_track(src, disc.value(), a, a.tracks[0]);
    ASSERT_FALSE(audio.ok());
    EXPECT_EQ(audio.error().code, ErrorCode::unsupported);
}

/// Reads DST frames that hold plain DSD as DSD audio.
TEST(Sacd, ReadsUncodedDstFrames) {
    SacdTestDisc d;
    d.dst = true;
    d.tracks = {SacdTestTrack{6, "Plain", "", ""}};
    d.dst_frames = plain_dst_frames(6, 2);
    MemorySource src = source_for(d);
    auto disc = read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const SacdArea& a = *disc.value().stereo;
    auto audio = read_sacd_track(src, disc.value(), a, a.tracks[0]);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    expect_track_bytes(audio.value(), 0, 6, 2);
}

/// Gives errors for images that are not SACD images or that are damaged.
TEST(Sacd, RejectsBadImages) {
    MemorySource zeros(std::vector<u8>(600 * 2048, 0), 2048);
    auto none = read_sacd(zeros);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::parse);

    MemorySource tiny(std::vector<u8>(4096, 0), 2048);
    EXPECT_FALSE(read_sacd(tiny).ok());

    SacdTestDisc d = two_tracks();
    std::vector<u8> img = build_sacd(d);
    std::vector<u8> no_trl = img;
    std::memcpy(no_trl.data() + 545 * 2048, "XXXXXXXX", 8);  // SACDTRL1 of TOC-1.
    MemorySource a(std::move(no_trl), 2048);
    auto missing = read_sacd(a);
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::parse);

    std::vector<u8> rate = img;
    rate[544 * 2048 + 20] = 5;
    MemorySource b(std::move(rate), 2048);
    auto unsupported = read_sacd(b);
    ASSERT_FALSE(unsupported.ok());
    EXPECT_EQ(unsupported.error().code, ErrorCode::unsupported);

    // A packet that runs past the end of its sector, as in an encrypted image.
    std::vector<u8> broken = img;
    broken[553 * 2048 + 1] = 0x17;
    broken[553 * 2048 + 2] = 0xFF;
    MemorySource c(std::move(broken), 2048);
    auto disc = read_sacd(c);
    ASSERT_TRUE(disc.ok());
    auto audio = read_sacd_track(c, disc.value(), *disc.value().stereo, disc.value().stereo->tracks[0]);
    ASSERT_FALSE(audio.ok());
    EXPECT_EQ(audio.error().code, ErrorCode::parse);
}

/// Converts Latin-1 text to UTF-8 and keeps the text of other character sets.
TEST(Sacd, ConvertsText) {
    EXPECT_EQ(sacd_text_to_utf8("Caf\xE9", 2), "Caf\xC3\xA9");
    EXPECT_EQ(sacd_text_to_utf8("a\tb", 1), "a b");
    EXPECT_EQ(sacd_text_to_utf8("\xE9", 4), "\xE9");
    EXPECT_EQ(sacd_text_to_utf8("", 2), "");
}

}  // namespace
}  // namespace dc::fs
