// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/cue.hpp>

#include <deckcast/disc_jobs/cue_sheet.hpp>

namespace dc::disc_jobs {
namespace {

/// Makes the album and the files of a three-track disc with pregaps of 0, 150 and 300 sectors.
std::vector<CueTrackFile> make_files(GapMode mode, AlbumMetadata& album) {
    cd::Toc toc;
    for (int i = 0; i < 3; ++i) {
        cd::TocTrack t;
        t.number = i + 1;
        t.lba = i * 10000;
        toc.tracks.push_back(t);
    }
    toc.leadout = 30000;
    toc.tracks[1].pre_emphasis = true;
    const std::vector<s32> pregaps{0, 150, 300};
    album = empty_album(1, 3);
    album.artist = "Ann \"A\" Artist";
    album.title = "Album";
    album.tracks[0].title = "One";
    std::vector<CueTrackFile> files;
    for (const auto& p : plan_track_files(toc, pregaps, mode)) {
        CueTrackFile f;
        f.plan = p;
        f.file_name = "0" + std::to_string(p.number) + ".flac";
        f.pre_emphasis = toc.tracks[p.toc_index].pre_emphasis;
        files.push_back(f);
    }
    files[2].isrc = "USABC2600003";
    return files;
}

/// Checks append to next: each file starts with INDEX 00 at 0, and INDEX 01 after the pregap.
TEST(CueSheet, AppendToNextParses) {
    AlbumMetadata album;
    const auto files = make_files(GapMode::append_to_next, album);
    const auto text = make_cue_sheet(album, files, GapMode::append_to_next, "0123456789012", "DeckCast Dub");
    auto sheet = formats::parse_cue(text);
    ASSERT_TRUE(sheet.ok()) << sheet.error().message;
    const auto& s = sheet.value();
    EXPECT_EQ(s.catalog, "0123456789012");
    EXPECT_EQ(s.performer, "Ann 'A' Artist");
    ASSERT_EQ(s.files.size(), 3U);
    EXPECT_EQ(s.files[0].tracks[0].title, "One");
    ASSERT_EQ(s.files[1].tracks[0].indexes.size(), 2U);
    EXPECT_EQ(s.files[1].tracks[0].indexes[0].number, 0);
    EXPECT_EQ(s.files[1].tracks[0].indexes[0].frames, 0U);
    EXPECT_EQ(s.files[1].tracks[0].indexes[1].frames, 150U);
    EXPECT_EQ(s.files[1].tracks[0].flags, std::vector<std::string>{"PRE"});
    EXPECT_EQ(s.files[2].tracks[0].indexes[1].frames, 300U);
    EXPECT_EQ(s.files[2].tracks[0].isrc, "USABC2600003");
    EXPECT_NE(text.find("\r\n"), std::string::npos);
}

/// Checks leave out: the pregaps are PREGAP lines.
TEST(CueSheet, LeaveOutUsesPregap) {
    AlbumMetadata album;
    const auto files = make_files(GapMode::leave_out, album);
    auto sheet = formats::parse_cue(make_cue_sheet(album, files, GapMode::leave_out, "", ""));
    ASSERT_TRUE(sheet.ok());
    const auto& s = sheet.value();
    ASSERT_EQ(s.files.size(), 3U);
    EXPECT_FALSE(s.files[0].tracks[0].pregap.has_value());
    EXPECT_EQ(s.files[1].tracks[0].pregap, 150U);
    EXPECT_EQ(s.files[2].tracks[0].pregap, 300U);
    EXPECT_EQ(s.files[2].tracks[0].start(), 0U);
}

/// Checks append to previous: the TRACK line and INDEX 00 of a track with a pregap are in the file before it.
TEST(CueSheet, AppendToPreviousPutsIndex0InThePreviousFile) {
    AlbumMetadata album;
    const auto files = make_files(GapMode::append_to_previous, album);
    const auto text = make_cue_sheet(album, files, GapMode::append_to_previous, "", "");
    const std::string expected_part =
        "FILE \"01.flac\" WAVE\r\n"
        "  TRACK 01 AUDIO\r\n"
        "    TITLE \"One\"\r\n"
        "    PERFORMER \"Ann 'A' Artist\"\r\n"
        "    INDEX 01 00:00:00\r\n"
        "  TRACK 02 AUDIO\r\n"
        "    PERFORMER \"Ann 'A' Artist\"\r\n"
        "    FLAGS PRE\r\n"
        "    INDEX 00 02:11:25\r\n"
        "FILE \"02.flac\" WAVE\r\n"
        "    INDEX 01 00:00:00\r\n";
    EXPECT_NE(text.find(expected_part), std::string::npos) << text;
}

}  // namespace
}  // namespace dc::disc_jobs
