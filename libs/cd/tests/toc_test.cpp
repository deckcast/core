// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"

#include <deckcast/base/types.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/toc.hpp>

#include <gtest/gtest.h>

#include <limits>

namespace dc::cd {
namespace {

using test::set_length;
using test::toc_response;

/// Appends one full TOC descriptor (ADR 1) with an MSF address.
void full_entry(std::vector<u8>& out, int session, u8 control, int point, s32 lba) {
    const s32 frames = lba + 150;
    out.push_back(static_cast<u8>(session));
    out.push_back(static_cast<u8>(0x10U | control));
    out.push_back(0);
    out.push_back(static_cast<u8>(point));
    out.insert(out.end(), {0, 0, 0, 0});
    out.push_back(static_cast<u8>(frames / 4500));
    out.push_back(static_cast<u8>(frames / 75 % 60));
    out.push_back(static_cast<u8>(frames % 75));
}

/// Reads the session information of READ TOC format 1, and refuses a response with no descriptor.
TEST(Toc, SessionInfo) {
    const std::vector<u8> response{0, 10, 1, 2, 0, 0x14, 3, 0, 0, 0, 0x2C, 0x88};
    auto info = parse_session_info(response);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().first_session, 1);
    EXPECT_EQ(info.value().last_session, 2);
    EXPECT_EQ(info.value().first_track, 3);
    EXPECT_EQ(info.value().start, 11400);
    EXPECT_TRUE(info.value().data);
    EXPECT_FALSE(parse_session_info(std::vector<u8>{0, 2, 1, 1}).ok());
}

/// A format 0 response gives the tracks, the flags and the lead-out.
TEST(Toc, ParsesFormatZero) {
    auto response = toc_response({0, 15213, 32164, 46442, 63264, 80339}, 95312);
    response[5] = 0x11;  // Track 1: pre-emphasis.
    const auto toc = parse_toc(response);
    ASSERT_TRUE(toc.ok()) << toc.error().message;
    ASSERT_EQ(toc.value().tracks.size(), 6U);
    EXPECT_EQ(toc.value().first_track(), 1);
    EXPECT_EQ(toc.value().last_track(), 6);
    EXPECT_EQ(toc.value().leadout, 95312);
    EXPECT_TRUE(toc.value().tracks[0].pre_emphasis);
    EXPECT_FALSE(toc.value().tracks[1].pre_emphasis);
    EXPECT_TRUE(toc.value().tracks[1].audio);
    EXPECT_EQ(toc.value().track_sectors(0), 15213);
    EXPECT_EQ(toc.value().track_sectors(5), 95312 - 80339);
    EXPECT_EQ(toc.value().audio_leadout(), 95312);
}

/// A data track after the audio is an enhanced CD: the audio ends 11400 sectors before it.
TEST(Toc, EnhancedCdFromFormatZero) {
    const auto toc = parse_toc(toc_response({0, 20000, 40000}, 90000, {false, false, true}));
    ASSERT_TRUE(toc.ok());
    EXPECT_FALSE(toc.value().tracks[2].audio);
    EXPECT_EQ(toc.value().tracks[2].session, 2);
    EXPECT_EQ(toc.value().audio_leadout(), 40000 - 11400);
    EXPECT_EQ(toc.value().track_end(1), 40000 - 11400);
    EXPECT_EQ(toc.value().audio_tracks(), (std::vector<usize>{0, 1}));
}

/// A data track first is a mixed-mode disc with one session.
TEST(Toc, MixedModeFromFormatZero) {
    const auto toc = parse_toc(toc_response({0, 30000, 50000}, 90000, {true, false, false}));
    ASSERT_TRUE(toc.ok());
    EXPECT_EQ(toc.value().tracks[0].session, 1);
    EXPECT_EQ(toc.value().audio_leadout(), 90000);
    EXPECT_EQ(toc.value().audio_tracks(), (std::vector<usize>{1, 2}));
}

/// Responses that are too short, cut, or out of order are refused.
TEST(Toc, RefusesBadResponses) {
    EXPECT_FALSE(parse_toc(std::vector<u8>{0, 2}).ok());
    auto cut = toc_response({0, 1000}, 2000);
    cut.resize(cut.size() - 3);
    cut[1] = static_cast<u8>(cut.size() - 2);
    EXPECT_FALSE(parse_toc(cut).ok());
    EXPECT_FALSE(parse_toc(toc_response({1000, 500}, 2000)).ok());
    EXPECT_FALSE(parse_toc(toc_response({0, 1000}, 900)).ok());
}

/// A full TOC gives the sessions and the lead-out of each session.
TEST(Toc, ParsesFullToc) {
    std::vector<u8> response{0, 0, 1, 2};
    full_entry(response, 1, 0x0, 0xA0, 0);  // First track (point A0): ignored here.
    full_entry(response, 1, 0x0, 1, 0);
    full_entry(response, 1, 0x0, 2, 20000);
    full_entry(response, 1, 0x0, 0xA2, 40000);
    full_entry(response, 2, 0x4, 3, 51400);
    full_entry(response, 2, 0x4, 0xA2, 60000);
    set_length(response);
    const auto toc = parse_full_toc(response);
    ASSERT_TRUE(toc.ok()) << toc.error().message;
    ASSERT_EQ(toc.value().tracks.size(), 3U);
    EXPECT_EQ(toc.value().tracks[2].session, 2);
    EXPECT_FALSE(toc.value().tracks[2].audio);
    EXPECT_EQ(toc.value().session_leadouts, (std::vector<s32>{40000, 60000}));
    EXPECT_EQ(toc.value().leadout, 60000);
    EXPECT_EQ(toc.value().audio_leadout(), 40000);
    EXPECT_EQ(toc.value().track_sectors(2), 60000 - 51400);
}

/// The PSEC field of point A0h gives the disc type: 10h is a CD-i disc.
TEST(Toc, ReadsTheDiscType) {
    const auto toc_of_type = [](int psec) {
        std::vector<u8> response{0, 0, 1, 1};
        full_entry(response, 1, 0x0, 0xA0, psec * 75 - 150);  // PMIN 0, PSEC = the type, PFRAME 0.
        full_entry(response, 1, 0x4, 1, 0);
        full_entry(response, 1, 0x4, 0xA2, 30000);
        set_length(response);
        return parse_full_toc(response).value().disc_type;
    };
    EXPECT_EQ(toc_of_type(0x10), DiscType::cd_i);
    EXPECT_EQ(toc_of_type(0x20), DiscType::cd_rom_xa);
    EXPECT_EQ(toc_of_type(0x00), DiscType::cd_da_or_rom);
    EXPECT_EQ(toc_of_type(0x05), DiscType::unknown);
    EXPECT_STREQ(to_string(DiscType::cd_i), "CD-i");
    EXPECT_EQ(parse_toc(toc_response({0, 1000}, 2000)).value().disc_type, DiscType::unknown);
}

/// A full TOC without a lead-out for a session is refused.
TEST(Toc, FullTocNeedsLeadouts) {
    std::vector<u8> response{0, 0, 1, 1};
    full_entry(response, 1, 0x0, 1, 0);
    set_length(response);
    EXPECT_FALSE(parse_full_toc(response).ok());
}

/// Checks zero, one sector and the change from 74 sectors to one second.
TEST(FormatSectorTime, ZeroAndSmallValues) {
    EXPECT_EQ(format_sector_time(0), "0:00.00");
    EXPECT_EQ(format_sector_time(1), "0:00.01");
    EXPECT_EQ(format_sector_time(74), "0:00.74");
    EXPECT_EQ(format_sector_time(75), "0:01.00");
}

/// Checks that the minutes do not wrap at 60 or at 99.
TEST(FormatSectorTime, MinutesHaveNoLimit) {
    EXPECT_EQ(format_sector_time(60 * 75), "1:00.00");
    EXPECT_EQ(format_sector_time(3 * 60 * 75 + 42 * 75 + 8), "3:42.08");
    EXPECT_EQ(format_sector_time(80 * 60 * 75), "80:00.00");
    EXPECT_EQ(format_sector_time(150 * 60 * 75), "150:00.00");
}

/// Checks the minus sign of positions before LBA 0.
TEST(FormatSectorTime, NegativeValues) {
    EXPECT_EQ(format_sector_time(-150), "-0:02.00");
    EXPECT_EQ(format_sector_time(-1), "-0:00.01");
    // The smallest value does not overflow.
    EXPECT_FALSE(format_sector_time(std::numeric_limits<s64>::min()).empty());
}

}  // namespace
}  // namespace dc::cd
