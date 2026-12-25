// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/reports.hpp>

#include "station.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;

/// Makes an entry of three minutes.
AsRunEntry entry(ItemKind kind, AsRunState state, s64 starts_ms, dc::s64 media, const char* title, const char* artist,
                 s64 listeners) {
    AsRunEntry e;
    e.kind = kind;
    e.state = state;
    e.planned_ms = starts_ms;
    e.starts_ms = starts_ms;
    e.ends_ms = starts_ms + 3 * minute;
    e.media = media;
    e.title = title;
    e.artist = artist;
    e.listeners = listeners;
    return e;
}

/// Makes the log of a short time.
std::vector<AsRunEntry> sample() {
    std::vector<AsRunEntry> log{
        entry(ItemKind::song, AsRunState::played, monday, 7, "Song B", "Zoë", 100),
        entry(ItemKind::advert, AsRunState::played, monday + 3 * minute, 8, "Shoes", "Shop", 110),
        entry(ItemKind::advert, AsRunState::cut, monday + 6 * minute, 8, "Shoes", "Shop", 90),
        entry(ItemKind::advert, AsRunState::skipped, monday + 9 * minute, 9, "Bread", "Baker", -1),
        entry(ItemKind::song, AsRunState::cut, monday + 12 * minute, 7, "Song B", "Zoë", 50),
        entry(ItemKind::song, AsRunState::failed, monday + 15 * minute, 7, "Song B", "Zoë", 50),
        entry(ItemKind::song, AsRunState::played, monday + 18 * minute, 0, "Song A", "Abe", 10),
        entry(ItemKind::graphic, AsRunState::played, monday + 18 * minute, 0, "Logo", "", -1),
        entry(ItemKind::live, AsRunState::played, monday + 21 * minute, 0, "News", "", 10)};
    log[8].source = "Studio 1";
    log[8].person = "Sam";
    log[8].planned_ms = 0;
    return log;
}

/// The scope of the tests.
ReportScope scope(const char* zone = "UTC") {
    return {"FM", dc::TimeZone::find(zone).value(), monday, monday + day};
}

/// Each row has one text for each column.
void expect_table(const dc::Report& report) {
    for (const auto& row : report.rows) {
        EXPECT_EQ(row.size(), report.columns.size()) << report.title;
    }
}

/// The as-run report has all the entries. A graphic does not add time.
TEST(Reports, AsRun) {
    const dc::Report report = as_run_report(scope("+02:00"), sample());
    expect_table(report);
    ASSERT_EQ(report.rows.size(), 9U);
    EXPECT_EQ(report.facts[0].value, "FM");
    EXPECT_TRUE(report.rows[0][0].ends_with(" 02:00:00 +02:00")) << report.rows[0][0];
    EXPECT_EQ(report.rows[0][2], "3:00");
    EXPECT_EQ(report.rows[3][2], "0:00");
    EXPECT_EQ(report.rows[8][1], "");
    EXPECT_EQ(report.rows[8][6], "Studio 1");
    EXPECT_EQ(report.rows[3][8], "");
    EXPECT_EQ(report.totals[0].value, "7");
    EXPECT_EQ(report.totals[1].value, "2");
    EXPECT_EQ(report.totals[2].value, "18:00");
}

/// The two times of the hour that occurs again in autumn are different.
TEST(Reports, HourThatOccursAgain) {
    if (!dc::has_time_zone_database()) {
        GTEST_SKIP() << "The system has no time zone database.";
    }
    const s64 change = 1'792'890'000'000;  // 2026-10-25 01:00 UTC.
    const std::vector log{entry(ItemKind::song, AsRunState::played, change - 30 * minute, 1, "A", "", 1),
                          entry(ItemKind::song, AsRunState::played, change + 30 * minute, 1, "A", "", 1)};
    const dc::Report report = as_run_report(scope("Europe/Paris"), log);
    EXPECT_EQ(report.rows[0][0], "2026-10-25 02:30:00 +02:00");
    EXPECT_EQ(report.rows[1][0], "2026-10-25 02:30:00 +01:00");
}

/// The proof of play has only the adverts.
TEST(Reports, ProofOfPlay) {
    const dc::Report report = proof_of_play_report(scope(), sample());
    expect_table(report);
    ASSERT_EQ(report.rows.size(), 3U);
    EXPECT_EQ(report.rows[2][3], "");
    EXPECT_EQ(report.totals[0].value, "1");
    EXPECT_EQ(report.totals[1].value, "1");
    EXPECT_EQ(report.totals[2].value, "1");
    EXPECT_EQ(report.totals[3].value, "6:00");
}

/// Plays of the same recording are one row. A failed song does not count.
TEST(Reports, MusicUse) {
    const std::vector<RecordingCodes> codes{{7, "USRC17607839", "Label"}};
    auto uses = music_use(sample(), codes);
    const MusicUse a{"Abe", "Song A", "", "", "", 1, 3 * minute, 10};
    const MusicUse b{"Zoë", "Song B", "", "USRC17607839", "Label", 2, 6 * minute, 150};
    EXPECT_EQ(uses, (std::vector{a, b}));
    const dc::Report report = royalty_report(scope(), uses);
    expect_table(report);
    EXPECT_EQ(report.totals[1].value, "3");

    auto log = sample();
    log[4].listeners = -1;
    uses = music_use(log);
    EXPECT_EQ(uses[1].performances, -1);
    EXPECT_EQ(royalty_report(scope(), uses).rows[1][7], "");
}

/// The text has the format of the regulation.
TEST(Reports, SoundExchange) {
    const std::vector<MusicUse> uses{{"Zoë", "A|B^", "Album", "USRC17607839", "", 2, 0, 150},
                                     {"Abe", "Song", "Album", "", "Label", 1, 0, 10},
                                     {"Abe", "No label", "Album", "", "", 1, 0, 10},
                                     {"Кино", "Song", "", "RUA000000001", "", 1, 0, 10}};
    const auto report = soundexchange_report({"Deck FM", 'A'}, scope(), uses);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().incomplete, 2U);
    EXPECT_TRUE(
        report.value().text.starts_with("^Deck FM^|^A^|^Zoe^|^A B ^|^USRC17607839^|^Album^|^^|150\r\n"
                                        "^Deck FM^|^A^|^Abe^|^Song^|^^|^Album^|^Label^|10\r\n"))
        << report.value().text;
    const std::string& name = report.value().file_name;
    EXPECT_TRUE(name.starts_with("DeckFM20"));
    EXPECT_EQ(name.substr(6, 8), name.substr(15, 8));  // One day.

    const auto code_of = [&](const WebcastService& service, const std::vector<MusicUse>& rows) {
        const auto failed = soundexchange_report(service, scope(), rows);
        return failed.ok() ? ErrorCode::internal : failed.error().code;
    };
    EXPECT_EQ(code_of({"", 'A'}, uses), ErrorCode::invalid_argument);
    EXPECT_EQ(code_of({"FM", 'Z'}, uses), ErrorCode::invalid_argument);
    EXPECT_EQ(code_of({"FM", 'A'}, {{"A", "B", "", "C", "", 1, 0, -1}}), ErrorCode::invalid_argument);
}

}  // namespace
