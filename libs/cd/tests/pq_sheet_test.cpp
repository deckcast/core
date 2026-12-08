// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/pq_sheet.hpp>

#include <gtest/gtest.h>

#include <string>

namespace {

/// Gives a two-track layout: track 2 has a 2-second pregap, an index 2, an ISRC and pre-emphasis.
dc::cd::DiscLayout two_tracks() {
    dc::cd::DiscLayout layout;
    dc::cd::BurnTrack first;
    first.sectors = 400;
    dc::cd::BurnTrack second;
    second.sectors = 500;
    second.pregap = 150;
    second.indexes = {300};
    second.isrc = "USABC2600001";
    second.pre_emphasis = true;
    layout.tracks = {first, second};
    layout.mcn = "0123456789012";
    return layout;
}

/// Checks the times.
TEST(PqSheet, Times) {
    EXPECT_EQ(dc::cd::format_absolute_msf(-150), "00:00:00");
    EXPECT_EQ(dc::cd::format_absolute_msf(0), "00:02:00");
    EXPECT_EQ(dc::cd::format_absolute_msf(359849), "79:59:74");
    EXPECT_EQ(dc::cd::format_length_msf(4574), "01:00:74");
    EXPECT_EQ(dc::cd::format_length_msf(-5), "00:00:00");
}

/// Checks the text of a PQ sheet, line by line.
TEST(PqSheet, Text) {
    auto layout = two_tracks();
    dc::cd::CdText text;
    text.blocks.emplace_back();
    text.blocks[0].album.title = "First Album";
    text.blocks[0].album.performer = "The Testers";
    text.blocks[0].tracks.resize(2);
    layout.cd_text = text;
    const std::string expected =
        "PQ sheet\n"
        "\n"
        "Title:        First Album\n"
        "Performer:    The Testers\n"
        "UPC/EAN:      0123456789012\n"
        "Tracks:       2\n"
        "Total time:   00:14:00\n"
        "Lead-out:     00:16:00\n"
        "CD-TEXT:      Yes\n"
        "R-W subcode:  No\n"
        "\n"
        "Track  Index  Start     Length    ISRC          Emphasis  Copy\n"
        "01     00     00:00:00\n"
        "01     01     00:02:00  00:05:25  -             No        No\n"
        "02     00     00:07:25\n"
        "02     01     00:09:25  00:06:50  USABC2600001  Yes       No\n"
        "02     02     00:13:25\n"
        "AA     01     00:16:00\n";
    EXPECT_EQ(dc::cd::format_pq_sheet(layout), expected);
}

/// Checks the CSV form.
TEST(PqSheet, Csv) {
    const std::string expected =
        "track,index,start,start_lba,length,isrc,pre_emphasis,copy_permitted\r\n"
        "1,0,00:00:00,-150,,,,\r\n"
        "1,1,00:02:00,0,00:05:25,,0,0\r\n"
        "2,0,00:07:25,400,,,,\r\n"
        "2,1,00:09:25,550,00:06:50,USABC2600001,1,0\r\n"
        "2,2,00:13:25,850,,,,\r\n"
        "AA,1,00:16:00,1050,,,,\r\n";
    EXPECT_EQ(dc::cd::format_pq_csv(two_tracks()), expected);
}

}  // namespace
