// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/cue.hpp>

#include <gtest/gtest.h>

#include <filesystem>

#include "bytes.hpp"

namespace {

using dc::formats::CueSheet;

/// A CUE sheet in the style of a CD rip, with a byte order mark and CRLF line ends.
constexpr std::string_view sample_sheet =
    "\xEF\xBB\xBF"
    "REM GENRE Electronic\r\n"
    "REM DATE 1999\r\n"
    "REM COMMENT \"Ripped with a test\"\r\n"
    "CATALOG 0724384960650\r\n"
    "PERFORMER \"The Example Band\"\r\n"
    "TITLE \"An Album, With Commas\"\r\n"
    "FILE \"Disc 1.wav\" WAVE\r\n"
    "  TRACK 01 AUDIO\r\n"
    "    TITLE \"Intro\"\r\n"
    "    PERFORMER \"The Example Band\"\r\n"
    "    ISRC GBAYE9900001\r\n"
    "    REM REPLAYGAIN_TRACK_GAIN -7.20 dB\r\n"
    "    INDEX 01 00:00:00\r\n"
    "  TRACK 02 AUDIO\r\n"
    "    TITLE Unquoted title\r\n"
    "    FLAGS DCP PRE\r\n"
    "    INDEX 00 03:58:50\r\n"
    "    INDEX 01 04:00:00\r\n"
    "  track 03 audio\r\n"
    "    PREGAP 00:02:00\r\n"
    "    INDEX 01 120:00:74\r\n"
    "    POSTGAP 00:01:00\r\n";

/// Checks the time conversions.
TEST(Cue, MsfConversion) {
    EXPECT_EQ(dc::formats::parse_msf("00:00:00"), 0U);
    EXPECT_EQ(dc::formats::parse_msf("04:00:00"), 4U * 60 * 75);
    EXPECT_EQ(dc::formats::parse_msf("01:02:03"), (62U * 75) + 3);
    EXPECT_EQ(dc::formats::parse_msf("120:00:74"), (7200U * 75) + 74);
    EXPECT_FALSE(dc::formats::parse_msf("00:60:00"));
    EXPECT_FALSE(dc::formats::parse_msf("00:00:75"));
    EXPECT_FALSE(dc::formats::parse_msf("00:00"));
    EXPECT_FALSE(dc::formats::parse_msf("aa:00:00"));
    EXPECT_EQ(dc::formats::format_msf((62U * 75) + 3), "01:02:03");
    EXPECT_EQ(dc::formats::format_msf((7200U * 75) + 74), "120:00:74");
}

/// Checks a sheet in the EAC style with one file for each track: the INDEX 00 of track 2 is in the
/// file of track 1, and its INDEX 01 is in the next file.
TEST(Cue, IndexInNextFile) {
    constexpr std::string_view text =
        "FILE \"01.wav\" WAVE\r\n"
        "  TRACK 01 AUDIO\r\n"
        "    INDEX 01 00:00:00\r\n"
        "  TRACK 02 AUDIO\r\n"
        "    TITLE \"Two\"\r\n"
        "    INDEX 00 03:58:50\r\n"
        "FILE \"02.wav\" WAVE\r\n"
        "    INDEX 01 00:00:00\r\n"
        "  TRACK 03 AUDIO\r\n"
        "    INDEX 01 02:00:00\r\n";
    const auto sheet = dc::formats::parse_cue(text);
    ASSERT_TRUE(sheet.ok()) << sheet.error().message;
    const auto& files = sheet.value().files;
    ASSERT_EQ(files.size(), 2U);
    ASSERT_EQ(files[0].tracks.size(), 2U);
    ASSERT_EQ(files[1].tracks.size(), 1U);
    const auto& two = files[0].tracks[1];
    EXPECT_EQ(two.title, "Two");
    ASSERT_EQ(two.indexes.size(), 2U);
    EXPECT_FALSE(two.indexes[0].file.has_value());
    EXPECT_EQ(two.indexes[1].file, 1U);
    EXPECT_EQ(two.indexes[1].frames, 0U);
    EXPECT_FALSE(files[1].tracks[0].indexes[0].file.has_value());
    EXPECT_EQ(dc::formats::format_cue(sheet.value()), text);
}

/// Checks that each field of the sample sheet is parsed.
TEST(Cue, ParsesSheet) {
    const auto result = dc::formats::parse_cue(sample_sheet);
    ASSERT_TRUE(result.ok()) << result.error().message;
    const CueSheet& s = result.value();
    EXPECT_EQ(s.catalog, "0724384960650");
    EXPECT_EQ(s.performer, "The Example Band");
    EXPECT_EQ(s.title, "An Album, With Commas");
    ASSERT_EQ(s.rems.size(), 3U);
    EXPECT_EQ(s.rems[0].key, "GENRE");
    EXPECT_EQ(s.rems[0].value, "Electronic");
    EXPECT_EQ(s.rems[2].value, "Ripped with a test");
    ASSERT_EQ(s.files.size(), 1U);
    EXPECT_EQ(s.files[0].path, "Disc 1.wav");
    EXPECT_EQ(s.files[0].type, "WAVE");
    const auto& tracks = s.files[0].tracks;
    ASSERT_EQ(tracks.size(), 3U);
    EXPECT_EQ(tracks[0].title, "Intro");
    EXPECT_EQ(tracks[0].isrc, "GBAYE9900001");
    ASSERT_EQ(tracks[0].rems.size(), 1U);
    EXPECT_EQ(tracks[0].rems[0].key, "REPLAYGAIN_TRACK_GAIN");
    EXPECT_EQ(tracks[0].rems[0].value, "-7.20 dB");
    EXPECT_EQ(tracks[1].title, "Unquoted title");
    EXPECT_EQ(tracks[1].flags, (std::vector<std::string>{"DCP", "PRE"}));
    ASSERT_EQ(tracks[1].indexes.size(), 2U);
    EXPECT_EQ(tracks[1].indexes[0].number, 0);
    EXPECT_EQ(tracks[1].start(), 4U * 60 * 75);
    EXPECT_EQ(tracks[2].number, 3);
    EXPECT_EQ(tracks[2].type, "audio");
    EXPECT_EQ(tracks[2].pregap, 150U);
    EXPECT_EQ(tracks[2].postgap, 75U);
}

/// Checks that a sheet survives formatting and parsing again.
TEST(Cue, RoundTrip) {
    const auto first = dc::formats::parse_cue(sample_sheet);
    ASSERT_TRUE(first.ok());
    const std::string text = dc::formats::format_cue(first.value());
    const auto second = dc::formats::parse_cue(text);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(dc::formats::format_cue(second.value()), text);
    EXPECT_NE(text.find("  TRACK 02 AUDIO\r\n"), std::string::npos);
    EXPECT_NE(text.find("    INDEX 00 03:58:50\r\n"), std::string::npos);
    EXPECT_NE(text.find("REM COMMENT \"Ripped with a test\"\r\n"), std::string::npos);
    EXPECT_NE(text.find("FILE \"Disc 1.wav\" WAVE\r\n"), std::string::npos);
}

/// Checks that a double quote in a value is written as a single quote.
TEST(Cue, ReplacesDoubleQuotes) {
    CueSheet sheet;
    sheet.title = "Say \"Hi\"";
    EXPECT_EQ(dc::formats::format_cue(sheet), "TITLE \"Say 'Hi'\"\r\n");
}

/// Checks that structural errors give a parse error with the line number.
TEST(Cue, RejectsBadStructure) {
    const auto no_file = dc::formats::parse_cue("TRACK 01 AUDIO\n");
    ASSERT_FALSE(no_file.ok());
    EXPECT_NE(no_file.error().message.find("line 1"), std::string::npos);
    EXPECT_FALSE(dc::formats::parse_cue("FILE a.wav WAVE\nINDEX 01 00:00:00\n").ok());
    EXPECT_FALSE(dc::formats::parse_cue("FILE a.wav WAVE\nTRACK 100 AUDIO\n").ok());
    EXPECT_FALSE(dc::formats::parse_cue("FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 0:61:00\n").ok());
    EXPECT_TRUE(dc::formats::parse_cue("").ok());
    EXPECT_TRUE(dc::formats::parse_cue("ARRANGER \"Unknown command\"\n").ok());
}

/// Checks writing and reading a file on disk.
TEST(Cue, FileRoundTrip) {
    const auto file = dc::formats::test::temp_file("cue_round_trip.cue");
    const auto sheet = dc::formats::parse_cue(sample_sheet);
    ASSERT_TRUE(sheet.ok());
    ASSERT_TRUE(dc::formats::write_cue(file, sheet.value()).ok());
    const auto back = dc::formats::read_cue(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(dc::formats::format_cue(back.value()), dc::formats::format_cue(sheet.value()));
}

}  // namespace
