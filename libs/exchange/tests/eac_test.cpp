// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/eac.hpp>

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "test_util.hpp"

namespace {

/// An extraction log of EAC 1.6 for two tracks, compressed to FLAC.
constexpr std::string_view sample_log =
    "Exact Audio Copy V1.6 from 23. October 2020\r\n"
    "\r\n"
    "EAC extraction logfile from 9. December 2026, 10:00\r\n"
    "\r\n"
    "Band / Album / Deluxe\r\n"
    "\r\n"
    "Used drive  : PIONEER BD-RW   BDR-XD07   Adapter: 0  ID: 0\r\n"
    "\r\n"
    "Read mode               : Secure\r\n"
    "Read offset correction                      : 667\r\n"
    "\r\n"
    "TOC of the extracted CD\r\n"
    "\r\n"
    "     Track |   Start  |  Length  | Start sector | End sector \r\n"
    "    ---------------------------------------------------------\r\n"
    "        1  |  0:00.00 |  3:35.00 |         0    |    16124   \r\n"
    "        2  |  3:35.00 |  4:00.00 |     16125    |    34124   \r\n"
    "\r\n"
    "Track  1\r\n"
    "\r\n"
    "     Filename C:\\Rips\\Album\\01 - First.wav\r\n"
    "\r\n"
    "     Peak level 98.0 %\r\n"
    "     Extraction speed 4.2 X\r\n"
    "     Track quality 100.0 %\r\n"
    "     Test CRC 1A2B3C4D\r\n"
    "     Copy CRC 1A2B3C4D\r\n"
    "     Accurately ripped (confidence 12)  [89ABCDEF]  (AR v2)\r\n"
    "     Copy OK\r\n"
    "\r\n"
    "Track  2\r\n"
    "\r\n"
    "     Filename C:\\Rips\\Album\\02 - Second.wav\r\n"
    "\r\n"
    "     Peak level 100.0 %\r\n"
    "     Copy CRC DEADBEEF\r\n"
    "     Track not present in AccurateRip database\r\n"
    "     Copy finished\r\n"
    "\r\n"
    "No errors occurred\r\n"
    "\r\n"
    "End of status report\r\n";

/// The CUE sheet of the same rip.
constexpr std::string_view sample_cue =
    "REM GENRE Rock\r\n"
    "REM DATE 1999\r\n"
    "REM COMMENT \"ExactAudioCopy v1.6\"\r\n"
    "CATALOG 0123456789012\r\n"
    "PERFORMER \"Band\"\r\n"
    "TITLE \"Album / Deluxe\"\r\n"
    "FILE \"01 - First.wav\" WAVE\r\n"
    "  TRACK 01 AUDIO\r\n"
    "    TITLE \"First\"\r\n"
    "    PERFORMER \"Band feat. Guest\"\r\n"
    "    SONGWRITER \"Writer\"\r\n"
    "    ISRC USABC9900001\r\n"
    "    INDEX 01 00:00:00\r\n"
    "  TRACK 02 AUDIO\r\n"
    "    TITLE \"Second\"\r\n"
    "    PERFORMER \"Band\"\r\n"
    "    INDEX 00 03:33:00\r\n"
    "FILE \"02 - Second.wav\" WAVE\r\n"
    "    INDEX 01 00:00:00\r\n";

/// Writes bytes to a file.
void write(const std::filesystem::path& file, std::string_view bytes) {
    std::ofstream out(file, std::ios::binary);
    out << bytes;
}

/// Checks the fields of the log.
TEST(Eac, ParseLog) {
    auto log = dc::exchange::parse_eac_log(sample_log);
    ASSERT_TRUE(log.ok()) << log.error().message;
    EXPECT_EQ(log.value().program, "Exact Audio Copy V1.6");
    EXPECT_EQ(log.value().artist, "Band");
    EXPECT_EQ(log.value().album, "Album / Deluxe");
    EXPECT_EQ(log.value().drive, "PIONEER BD-RW   BDR-XD07   Adapter: 0  ID: 0");
    EXPECT_EQ(log.value().read_offset, 667);
    ASSERT_EQ(log.value().tracks.size(), 2U);
    const auto& one = log.value().tracks[0];
    EXPECT_EQ(one.number, 1);
    EXPECT_EQ(one.filename, "C:\\Rips\\Album\\01 - First.wav");
    EXPECT_EQ(one.peak_percent, 98.0);
    EXPECT_EQ(one.test_crc, 0x1A2B3C4DU);
    EXPECT_EQ(one.copy_crc, 0x1A2B3C4DU);
    EXPECT_EQ(one.accurate_confidence, 12);
    EXPECT_TRUE(one.copy_ok);
    const auto& two = log.value().tracks[1];
    EXPECT_FALSE(two.test_crc);
    EXPECT_EQ(two.copy_crc, 0xDEADBEEFU);
    EXPECT_FALSE(two.accurate_confidence);
    EXPECT_FALSE(two.copy_ok);
    EXPECT_FALSE(log.value().range_file);

    EXPECT_FALSE(dc::exchange::parse_eac_log("Hello\nWorld\n").ok());
}

/// Checks a log of Ripper, in UTF-16LE with a byte order mark as EAC also writes it, and a range rip.
TEST(Eac, ParseRipperAndRangeLog) {
    const std::string_view ascii =
        "DeckCast - Ripper extraction logfile from 9. December 2026, 10:00 UTC\r\n\r\nA / B\r\n\r\n"
        "Range status and errors\r\n\r\nSelected range\r\n\r\n     Filename D:\\B.flac\r\n\r\n     Copy CRC "
        "00000001\r\n";
    std::string utf16 = "\xFF\xFE";
    for (const char c : ascii) {
        utf16.push_back(c);
        utf16.push_back('\0');
    }
    auto log = dc::exchange::parse_eac_log(utf16);
    ASSERT_TRUE(log.ok()) << log.error().message;
    EXPECT_EQ(log.value().program, "DeckCast - Ripper");
    EXPECT_EQ(log.value().album, "B");
    EXPECT_EQ(log.value().range_file, "D:\\B.flac");
    EXPECT_TRUE(log.value().tracks.empty());
}

/// Checks the CUE sheet fields, with INDEX 01 of track 2 in the next file, and a round trip.
TEST(Eac, CueSheet) {
    auto sheet = dc::exchange::parse_cue_sheet(sample_cue);
    ASSERT_TRUE(sheet.ok()) << sheet.error().message;
    EXPECT_EQ(sheet.value().performer, "Band");
    EXPECT_EQ(sheet.value().title, "Album / Deluxe");
    EXPECT_EQ(sheet.value().catalog, "0123456789012");
    EXPECT_EQ(sheet.value().rem.at("GENRE"), "Rock");
    EXPECT_EQ(sheet.value().rem.at("COMMENT"), "ExactAudioCopy v1.6");
    ASSERT_EQ(sheet.value().tracks.size(), 2U);
    EXPECT_EQ(sheet.value().tracks[0].songwriter, "Writer");
    EXPECT_EQ(sheet.value().tracks[0].isrc, "USABC9900001");
    EXPECT_EQ(sheet.value().tracks[1].file, "02 - Second.wav");
    EXPECT_EQ(sheet.value().tracks[1].title, "Second");

    dc::exchange::CueSheet image;
    image.title = "Image";
    image.tracks.push_back({1, "CD.flac", "A", "P", "", "", 0});
    image.tracks.push_back({2, "CD.flac", "B", "P", "", "", 16125});
    const std::string text = dc::exchange::format_cue_sheet(image);
    EXPECT_NE(text.find("INDEX 01 03:35:00"), std::string::npos) << text;
    auto back = dc::exchange::parse_cue_sheet(text);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value(), image);
    auto again = dc::exchange::parse_cue_sheet(dc::exchange::format_cue_sheet(sheet.value()));
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value(), sheet.value());

    EXPECT_FALSE(dc::exchange::parse_cue_sheet("TITLE \"x\"\n").ok());
}

/// Checks the import of a rip folder with FLAC files, and the CUE sheet export of a playlist.
TEST(Eac, ImportRipAndExportCue) {
    dc::exchange::test::TempFolder folder("eac");
    write(folder.path() / "Album.log", sample_log);
    write(folder.path() / "Album.cue", sample_cue);
    write(folder.path() / "01 - First.flac", "fLaC");
    write(folder.path() / "02 - Second.flac", "fLaC");
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    auto report = dc::exchange::import_eac_rip(*lib, folder.path() / "Album.log");
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks_added, 2);
    EXPECT_TRUE(report.value().warnings.empty());

    auto first = lib->find_track_by_path(folder.path() / "01 - First.flac");
    ASSERT_TRUE(first.ok() && first.value());
    const auto& t = *first.value();
    EXPECT_EQ(t.title, "First");
    EXPECT_EQ(t.artist, "Band feat. Guest");
    EXPECT_EQ(t.album_artist, "Band");
    EXPECT_EQ(t.album, "Album / Deluxe");
    EXPECT_EQ(t.composer, "Writer");
    EXPECT_EQ(t.isrc, "USABC9900001");
    EXPECT_EQ(t.barcode, "0123456789012");
    EXPECT_EQ(t.date, "1999");
    EXPECT_EQ(t.genre, "Rock");
    EXPECT_EQ(t.track_number, 1);
    EXPECT_EQ(t.track_total, 2);

    // Without the CUE sheet, the titles come from the file names.
    std::filesystem::remove(folder.path() / "Album.cue");
    std::filesystem::remove(folder.path() / "02 - Second.flac");
    auto lib2 = dc::exchange::test::open_library();
    auto bare = dc::exchange::import_eac_rip(*lib2, folder.path() / "Album.log");
    ASSERT_TRUE(bare.ok()) << bare.error().message;
    EXPECT_EQ(bare.value().tracks_added, 1);
    EXPECT_EQ(bare.value().warnings.size(), 2U);
    auto only = lib2->find_track_by_path(folder.path() / "01 - First.flac");
    ASSERT_TRUE(only.ok() && only.value());
    EXPECT_EQ(only.value()->title, "01 - First");
    EXPECT_EQ(only.value()->album, "Album / Deluxe");

    auto ids = lib->track_ids();
    ASSERT_TRUE(ids.ok());
    auto playlist = lib->create_playlist("Mix CD");
    ASSERT_TRUE(playlist.ok());
    ASSERT_TRUE(lib->insert_into_playlist(playlist.value(), ids.value()).ok());
    const auto cue = folder.path() / "mix.cue";
    auto exported = dc::exchange::export_cue_sheet(*lib, playlist.value(), cue);
    ASSERT_TRUE(exported.ok()) << exported.error().message;
    EXPECT_EQ(exported.value().tracks_written, 2);
    std::ifstream in(cue, std::ios::binary);
    auto sheet = dc::exchange::parse_cue_sheet(std::string((std::istreambuf_iterator<char>(in)), {}));
    ASSERT_TRUE(sheet.ok());
    EXPECT_EQ(sheet.value().title, "Mix CD");
    EXPECT_EQ(sheet.value().performer, "Band");
    ASSERT_EQ(sheet.value().tracks.size(), 2U);
    EXPECT_EQ(sheet.value().tracks[1].title, "Second");
    EXPECT_EQ(dc::path_from_utf8(sheet.value().tracks[1].file), folder.path() / "02 - Second.flac");
}

/// Checks that a range rip is refused.
TEST(Eac, RangeRipIsRefused) {
    dc::exchange::test::TempFolder folder("eac_range");
    write(folder.path() / "CD.log",
          "EAC extraction logfile from 1. May 2026\nA / B\nRange status and errors\nSelected range\n"
          "Filename C:\\CD.wav\n");
    auto lib = dc::exchange::test::open_library();
    auto report = dc::exchange::import_eac_rip(*lib, folder.path() / "CD.log");
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, dc::ErrorCode::unsupported);
}

}  // namespace
