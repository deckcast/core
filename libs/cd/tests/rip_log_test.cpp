// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"

#include <deckcast/cd/rip_log.hpp>

#include <gtest/gtest.h>

namespace dc::cd {
namespace {

/// Tells if text contains a part.
bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

/// Addresses are minutes, seconds and frames.
TEST(RipLog, FormatsMsf) {
    EXPECT_EQ(format_msf(0), "00:00.00");
    EXPECT_EQ(format_msf(95312), "21:10.62");
    EXPECT_EQ(format_msf(-1), "-00:00.01");
}

/// The log lists the drive, the settings, the TOC, each track and a summary.
TEST(RipLog, WritesTheLog) {
    RipLog log;
    log.program = "DeckCast Ripper 1.0";
    log.date = "2026-12-08 10:00";
    log.artist = "Ada Vale";
    log.album = "Night Signals";
    log.drive = {5, "EMULATE", "TEST DRIVE", "0001"};
    log.options.read_offset = 6;
    log.c2_used = true;
    log.toc = test::six_track_toc();
    log.accuraterip = accuraterip_disc_id(log.toc).value();
    log.accuraterip_found = true;

    RipLogTrack good;
    good.rip.number = 1;
    good.rip.sectors = 15213;
    good.rip.crc32 = 0x1234ABCD;
    good.rip.accuraterip_v2 = 0xDEADBEEF;
    good.rip.peak = 0.987;
    good.accuraterip = AccurateRipMatch{0, 12, 15};
    good.file = "01 Opening.flac";
    RipLogTrack bad;
    bad.rip.number = 2;
    bad.rip.first_lba = 15213;
    bad.rip.suspicious = {15213 + 75, 15213 + 76};
    bad.accuraterip = AccurateRipMatch{0, 0, 9};
    log.tracks = {good, bad};

    const std::string text = format_rip_log(log);
    EXPECT_TRUE(has(text, "DeckCast Ripper 1.0 rip log"));
    EXPECT_TRUE(has(text, "Drive: EMULATE TEST DRIVE (firmware 0001)"));
    EXPECT_TRUE(has(text, "Read offset correction: +6 samples"));
    EXPECT_TRUE(has(text, "C2 error pointers: yes"));
    EXPECT_TRUE(has(text, "dBAR-006-000513be-001b2231-3404f606.bin (found in the database)"));
    EXPECT_TRUE(has(text, "Copy CRC: 1234ABCD"));
    EXPECT_TRUE(has(text, "Peak level: 98.7 %"));
    EXPECT_TRUE(has(text, "AccurateRip: accurate (confidence v1 0, v2 12, of 15)"));
    EXPECT_TRUE(has(text, "AccurateRip: no match (9 rips in the database)"));
    EXPECT_TRUE(has(text, "Suspicious sectors: 2"));
    EXPECT_TRUE(has(text, "00:01.00 (LBA 15288)"));
    EXPECT_TRUE(has(text, "Tracks accurate in AccurateRip: 1 of 2"));
    EXPECT_TRUE(has(text, "Result: errors found"));
    EXPECT_TRUE(has(text, "      6 | 17:51.14 | 03:19.48 |     80339 |    95311 | audio"));
}

}  // namespace
}  // namespace dc::cd
