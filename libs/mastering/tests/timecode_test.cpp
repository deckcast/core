// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timecode.hpp>

#include <gtest/gtest.h>

#include <optional>

using dc::s64;

namespace {

using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the test uses many names.

/// One second of CD audio in samples.
constexpr s64 one_s = 44100;

/// Checks the rounding of sample positions to sectors.
TEST(Timecode, SectorRounding) {
    EXPECT_EQ(sector_floor(0), 0);
    EXPECT_EQ(sector_floor(587), 0);
    EXPECT_EQ(sector_floor(588), 1);
    EXPECT_EQ(sector_floor(-1), -1);
    EXPECT_EQ(sector_ceil(1), 1);
    EXPECT_EQ(sector_ceil(588), 1);
    EXPECT_EQ(sector_ceil(-587), 0);
    EXPECT_EQ(sector_nearest(293), 0);
    EXPECT_EQ(sector_nearest(294), 1);
    EXPECT_EQ(sector_to_samples(75), one_s);
}

/// Checks CD time with and without hours, and negative positions.
TEST(Timecode, CdTime) {
    EXPECT_EQ(format_time(0, TimeFormat::cd_time), "00:00:00");
    EXPECT_EQ(format_time(sector_to_samples(4 * 60 * 75 + 33 * 75 + 74), TimeFormat::cd_time), "04:33:74");
    EXPECT_EQ(format_time(sector_to_samples(75 * 3700), TimeFormat::cd_time), "61:40:00");
    EXPECT_EQ(format_time(sector_to_samples(75 * 3700), TimeFormat::cd_time, true), "1:01:40:00");
    EXPECT_EQ(format_time(-sector_to_samples(150), TimeFormat::cd_time), "-00:02:00");
    EXPECT_EQ(parse_time("04:33:74", TimeFormat::cd_time), sector_to_samples(4 * 60 * 75 + 33 * 75 + 74));
    EXPECT_EQ(parse_time("2:00", TimeFormat::cd_time), 120 * one_s);
    EXPECT_EQ(parse_time("1:01:40:00", TimeFormat::cd_time), sector_to_samples(75 * 3700));
    EXPECT_EQ(parse_time("-00:02:00", TimeFormat::cd_time), -sector_to_samples(150));
    EXPECT_EQ(parse_time("00:00:75", TimeFormat::cd_time), std::nullopt);
    EXPECT_EQ(parse_time("00:60:00", TimeFormat::cd_time), std::nullopt);
    EXPECT_EQ(parse_time("a:00:00", TimeFormat::cd_time), std::nullopt);
}

/// Checks the SMPTE rates and the drop-frame numbers.
TEST(Timecode, Smpte) {
    EXPECT_EQ(format_time(one_s, TimeFormat::smpte_25), "00:00:01:00");
    EXPECT_EQ(format_time(one_s / 2, TimeFormat::smpte_24), "00:00:00:12");
    EXPECT_EQ(format_time(3600 * one_s, TimeFormat::smpte_30), "01:00:00:00");
    // 29.97 non-drop runs slow: one hour of real time is 107892 frames = 00:59:56:12.
    EXPECT_EQ(format_time(3600 * one_s, TimeFormat::smpte_2997_nd), "00:59:56:12");
    // Drop frame stays with real time: one hour is 01:00:00;00.
    EXPECT_EQ(format_time(3600 * one_s, TimeFormat::smpte_2997_df), "01:00:00;00");
    // Frame 1800 (after the first minute) is shown as 00:01:00;02.
    const auto f1800 = parse_time("00:01:00;02", TimeFormat::smpte_2997_df);
    ASSERT_TRUE(f1800.has_value());
    EXPECT_EQ(format_time(*f1800, TimeFormat::smpte_2997_df), "00:01:00;02");
    EXPECT_EQ(parse_time("00:01:00;00", TimeFormat::smpte_2997_df), std::nullopt);
    EXPECT_TRUE(parse_time("00:10:00;00", TimeFormat::smpte_2997_df).has_value());
    EXPECT_EQ(parse_time("00:00:00:25", TimeFormat::smpte_25), std::nullopt);
}

/// Checks that each format reads back what it writes, at the start of each frame.
TEST(Timecode, RoundTrip) {
    for (const auto f : {TimeFormat::cd_time, TimeFormat::smpte_24, TimeFormat::smpte_25, TimeFormat::smpte_2997_nd,
                         TimeFormat::smpte_2997_df, TimeFormat::smpte_30, TimeFormat::samples, TimeFormat::seconds,
                         TimeFormat::time}) {
        for (s64 p : {s64{0}, s64{12345}, 61 * one_s + 777, 3 * 3600 * one_s + 99999}) {
            const auto text = format_time(p, f);
            const auto back = parse_time(text, f);
            ASSERT_TRUE(back.has_value()) << text;
            EXPECT_EQ(format_time(*back, f), text) << time_format_name(f);
            EXPECT_LE(*back, p) << text;
        }
        EXPECT_EQ(time_format_from_id(time_format_id(f)), f);
    }
}

/// Checks samples, seconds and clock time.
TEST(Timecode, PlainFormats) {
    EXPECT_EQ(format_time(123456, TimeFormat::samples), "123456");
    EXPECT_EQ(format_time(one_s * 3 / 2, TimeFormat::seconds), "1.500");
    EXPECT_EQ(format_time(3661 * one_s + one_s / 4, TimeFormat::time), "01:01:01.250");
    EXPECT_EQ(parse_time("1.5", TimeFormat::seconds), one_s * 3 / 2);
    EXPECT_EQ(parse_time("01:01:01.250", TimeFormat::time), 3661 * one_s + one_s / 4);
    EXPECT_EQ(parse_time("2:03.5", TimeFormat::time), 123 * one_s + one_s / 2);
    EXPECT_EQ(parse_time("x", TimeFormat::samples), std::nullopt);
    EXPECT_EQ(time_format_from_id("nope"), std::nullopt);
}

}  // namespace
