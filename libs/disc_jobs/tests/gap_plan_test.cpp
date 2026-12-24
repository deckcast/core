// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/disc_jobs/gap_plan.hpp>

namespace dc::disc_jobs {
namespace {

/// Makes a TOC with audio tracks at the starts and a lead-out.
cd::Toc make_toc(const std::vector<s32>& starts, s32 leadout) {
    cd::Toc toc;
    int number = 1;
    for (const auto lba : starts) {
        cd::TocTrack t;
        t.number = number++;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = leadout;
    return toc;
}

/// Checks the files of append to previous: the TOC ranges.
TEST(GapPlan, AppendToPrevious) {
    const auto toc = make_toc({0, 10000, 20000}, 30000);
    const std::vector<s32> pregaps{0, 150, 300};
    const auto files = plan_track_files(toc, pregaps, GapMode::append_to_previous);
    ASSERT_EQ(files.size(), 3U);
    EXPECT_EQ(files[0].first, 0);
    EXPECT_EQ(files[0].end, 10000);
    EXPECT_EQ(files[1].first, 10000);
    EXPECT_EQ(files[1].end, 20000);
    EXPECT_EQ(files[1].pregap, 150);
    EXPECT_EQ(files[2].first, 20000);
    EXPECT_EQ(files[2].end, 30000);
    EXPECT_EQ(files[2].pregap, 300);
    EXPECT_EQ(files[2].sectors(), 10000);
}

/// Checks that leave out drops the pregap of the next track from the end of each file.
TEST(GapPlan, LeaveOut) {
    const auto toc = make_toc({0, 10000, 20000}, 30000);
    const std::vector<s32> pregaps{0, 150, 300};
    const auto files = plan_track_files(toc, pregaps, GapMode::leave_out);
    ASSERT_EQ(files.size(), 3U);
    EXPECT_EQ(files[0].end, 10000 - 150);
    EXPECT_EQ(files[1].first, 10000);
    EXPECT_EQ(files[1].end, 20000 - 300);
    EXPECT_EQ(files[2].end, 30000);
}

/// Checks that append to next moves the pregap to the start of the file of its track.
TEST(GapPlan, AppendToNext) {
    const auto toc = make_toc({0, 10000, 20000}, 30000);
    const std::vector<s32> pregaps{0, 150, 300};
    const auto files = plan_track_files(toc, pregaps, GapMode::append_to_next);
    ASSERT_EQ(files.size(), 3U);
    EXPECT_EQ(files[0].first, 0);
    EXPECT_EQ(files[0].end, 10000 - 150);
    EXPECT_EQ(files[1].first, 10000 - 150);
    EXPECT_EQ(files[1].index1, 10000);
    EXPECT_EQ(files[1].end, 20000 - 300);
    EXPECT_EQ(files[2].first, 20000 - 300);
    EXPECT_EQ(files[2].end, 30000);
}

/// Checks that the pregap of track 1, a missing pregap and a pregap longer than a track are safe.
TEST(GapPlan, BadPregapsAreLimited) {
    const auto toc = make_toc({0, 500, 1000}, 1500);
    const std::vector<s32> pregaps{75, 9999};
    const auto files = plan_track_files(toc, pregaps, GapMode::append_to_next);
    ASSERT_EQ(files.size(), 3U);
    EXPECT_EQ(files[0].first, 0);
    EXPECT_EQ(files[0].pregap, 0);
    EXPECT_EQ(files[1].pregap, 500);
    EXPECT_EQ(files[1].first, 0);
    EXPECT_EQ(files[0].end, 0);
    EXPECT_EQ(files[2].pregap, 0);
}

/// Checks that a data track is not in the plan, and that the audio of an enhanced CD ends before the data session.
TEST(GapPlan, EnhancedCdSkipsTheDataTrack) {
    auto toc = make_toc({0, 20000, 40000}, 60000);
    toc.tracks[2].audio = false;
    toc.tracks[2].session = 2;
    const auto files = plan_track_files(toc, {}, GapMode::append_to_previous);
    ASSERT_EQ(files.size(), 2U);
    EXPECT_EQ(files[1].end, 40000 - cd::session_gap_sectors);
}

/// Checks the names of the gap modes.
TEST(GapPlan, ModeNames) {
    EXPECT_EQ(parse_gap_mode("previous"), GapMode::append_to_previous);
    EXPECT_EQ(parse_gap_mode("leave-out"), GapMode::leave_out);
    EXPECT_EQ(parse_gap_mode("next"), GapMode::append_to_next);
    EXPECT_FALSE(parse_gap_mode("other").has_value());
    EXPECT_STREQ(to_string(GapMode::leave_out), "leave out");
}

}  // namespace
}  // namespace dc::disc_jobs
