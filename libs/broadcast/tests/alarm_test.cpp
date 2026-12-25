// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/alarm.hpp>
#include <deckcast/broadcast/alarm_log.hpp>
#include <deckcast/broadcast/reports.hpp>

#include "db_test_util.hpp"
#include "server_env.hpp"
#include "station.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::f64;
using dc::s64;

constexpr f64 no_sound = -std::numeric_limits<f64>::infinity();

/// Gives the same value two times in each second of [from, to), and collects the changes.
std::vector<AlarmChange> run(AlarmMonitor& monitor, s64 from, s64 to, std::optional<f64> value) {
    std::vector<AlarmChange> changes;
    for (s64 at = from; at < to; at += 500) {
        if (auto change = monitor.update(at, value)) {
            changes.push_back(*change);
        }
    }
    return changes;
}

/// The names are for the log.
TEST(AlarmMonitor, Names) {
    EXPECT_EQ(name_of(AlarmKind::silence), "silence");
    EXPECT_EQ(name_of(AlarmKind::lost_link), "lost link");
    EXPECT_EQ(name_of(static_cast<AlarmKind>(99)), "unknown");
}

/// An alarm starts after the hold time and ends after the clear time. Its times are the times of the first values.
TEST(AlarmMonitor, HoldAndClear) {
    AlarmMonitor m(AlarmRule::silence(-50, 10'000), "Main");
    const auto good = run(m, 0, 20'000, -20);
    ASSERT_EQ(good.size(), 1U);  // This end closes an alarm of an earlier run of the program.
    EXPECT_FALSE(good[0].raised);
    EXPECT_TRUE(run(m, 20'000, 29'500, no_sound).empty());  // A short pause.
    EXPECT_TRUE(run(m, 29'500, 30'000, -20).empty());
    EXPECT_EQ(run(m, 30'000, 60'000, no_sound), (std::vector<AlarmChange>{{AlarmKind::silence, "Main", true, 30'000}}));
    EXPECT_TRUE(m.raised());
    EXPECT_TRUE(run(m, 60'000, 62'000, -20).empty());
    EXPECT_TRUE(run(m, 62'000, 63'000, no_sound).empty());
    EXPECT_EQ(run(m, 63'000, 80'000, -20), (std::vector<AlarmChange>{{AlarmKind::silence, "Main", false, 63'000}}));
    EXPECT_FALSE(m.raised());
}

/// Values that do not come and values that are not a number are wrong.
TEST(AlarmMonitor, NoValues) {
    AlarmMonitor m(AlarmRule::silence(), "Main");
    ASSERT_EQ(run(m, 0, 20'000, -20).size(), 1U);
    const auto stale = run(m, 20'000, 40'000, std::nullopt);
    ASSERT_EQ(stale.size(), 1U);
    EXPECT_TRUE(stale[0].raised);
    EXPECT_EQ(stale[0].at_ms, 19'500);  // The time of the last value.

    AlarmMonitor bad(AlarmRule::silence(), "Main");
    EXPECT_EQ(run(bad, 0, 20'000, std::numeric_limits<f64>::quiet_NaN()).size(), 1U);
    AlarmMonitor never(AlarmRule::silence(), "Main");
    EXPECT_EQ(run(never, 0, 20'000, std::nullopt).size(), 1U);
}

/// The loudness alarm has two limits, and silence does not start it.
TEST(AlarmMonitor, Loudness) {
    const AlarmRule rule = AlarmRule::loudness(-23, 3, 5'000);
    AlarmMonitor m(rule, "Main");
    EXPECT_TRUE(run(m, 0, 60'000, no_sound).empty());
    EXPECT_EQ(run(m, 60'000, 70'000, -15).size(), 1U);
    EXPECT_TRUE(m.raised());
    EXPECT_EQ(run(m, 70'000, 90'000, -23).size(), 1U);
    EXPECT_EQ(run(m, 90'000, 100'000, -30).size(), 1U);
    EXPECT_TRUE(m.raised());
}

/// A program can tell only the changes of a link, and use the monitor again without a value.
TEST(AlarmMonitor, Link) {
    AlarmMonitor m(AlarmRule::lost_link(5'000), "Stream");
    EXPECT_TRUE(run(m, 0, 60'000, std::nullopt).empty());
    EXPECT_FALSE(m.update(60'000, 0).has_value());
    const auto lost = run(m, 60'500, 70'000, std::nullopt);
    ASSERT_EQ(lost.size(), 1U);
    EXPECT_EQ(lost[0].at_ms, 60'000);
}

/// The picture rules start with a black picture and with a picture that does not change.
TEST(AlarmMonitor, Picture) {
    AlarmMonitor black(AlarmRule::black_picture(), "Program");
    EXPECT_TRUE(run(black, 0, 60'000, 0).at(0).raised);
    AlarmMonitor frozen(AlarmRule::frozen_picture(), "Program");
    EXPECT_FALSE(run(frozen, 0, 5'000, 0.01).at(0).raised);
    EXPECT_TRUE(run(frozen, 5'000, 60'000, 0).at(0).raised);
}

/// A step of the clock to an earlier time does not stop the monitor for that time.
TEST(AlarmMonitor, ClockGoesBack) {
    AlarmMonitor m(AlarmRule::silence(-50, 10'000), "Main");
    EXPECT_TRUE(run(m, 3'600'000, 3'605'000, no_sound).empty());
    const auto raised = run(m, 0, 11'000, no_sound);
    ASSERT_EQ(raised.size(), 1U);
    EXPECT_EQ(raised[0].at_ms, 0);
}

/// Runs a test on one back end.
class AlarmLogs : public dc::db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    AlarmLogs()
        : BackendTest({"broadcast_alarm", "broadcast_as_run", "broadcast_rundown_item", "broadcast_category_weight",
                       "broadcast_channel_rules", "broadcast_show_wheel", "broadcast_clock_slot",
                       "broadcast_clockwheel", "broadcast_show_change", "broadcast_show_time", "broadcast_show",
                       "broadcast_channel", "dc_schema_version", "dc_module_version", "dc_change"}) {}

    /// Opens the log.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto log = AlarmLog::open(config_, "air");
        ASSERT_TRUE(log.ok()) << log.error().message;
        log_ = std::move(log).value();
    }

    /// Writes a change that must not fail, and tells if the log changed.
    bool record(ChannelId channel, const AlarmChange& change) {
        const auto done = log_->record(channel, change);
        EXPECT_TRUE(done.ok()) << (done.ok() ? "" : done.error().message);
        return done.value_or(false);
    }

    std::unique_ptr<AlarmLog> log_;
};

/// A silent output starts an alarm, and the log shows the time and the person who answered.
TEST_P(AlarmLogs, SilentOutput) {
    AlarmMonitor monitor(AlarmRule::silence(), "Main output");
    const auto play = [&](s64 from, s64 to, f64 value) {
        for (const AlarmChange& change : run(monitor, from, to, value)) {
            record(1, change);
        }
    };
    play(monday, monday + minute, -20);
    EXPECT_TRUE(log_->open_alarms(1).value().empty());
    play(monday + minute, monday + 2 * minute, no_sound);
    const auto open = log_->open_alarms(1);
    ASSERT_TRUE(open.ok()) << open.error().message;
    ASSERT_EQ(open.value().size(), 1U);
    const auto answered = log_->answer(open.value()[0].id, "Sam", monday + 2 * minute, "Changed the cable");
    ASSERT_TRUE(answered.ok()) << answered.error().message;
    play(monday + 2 * minute, monday + 3 * minute, -20);
    EXPECT_TRUE(log_->open_alarms(1).value().empty());

    const auto alarms = log_->alarms(1, monday, monday + day);
    ASSERT_TRUE(alarms.ok()) << alarms.error().message;
    const Alarm expected{open.value()[0].id,  1,     AlarmKind::silence,  "Main output",      monday + minute,
                         monday + 2 * minute, "Sam", monday + 2 * minute, "Changed the cable"};
    EXPECT_EQ(alarms.value(), std::vector<Alarm>{expected});
    const dc::Report report = alarm_report({"FM", dc::TimeZone::utc(), monday, monday + day}, alarms.value());
    ASSERT_EQ(report.rows.size(), 1U);
    EXPECT_EQ(report.rows[0][2], "1:00");
    EXPECT_EQ(report.rows[0][3], "silence");
    EXPECT_EQ(report.rows[0][6], "Sam");
    EXPECT_EQ(report.totals[1].value, "0");
}

/// The first person stays in the log.
TEST_P(AlarmLogs, Answers) {
    ASSERT_TRUE(record(1, {AlarmKind::lost_link, "Stream", true, monday}));
    const AlarmId id = log_->open_alarms(1).value().at(0).id;
    EXPECT_EQ(log_->answer(id, "", monday).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(log_->answer(id + 1, "Sam", monday).error().code, ErrorCode::not_found);
    ASSERT_TRUE(log_->answer(id, "Sam", monday + 1).ok());
    EXPECT_EQ(log_->answer(id, "Kim", monday + 2).error().code, ErrorCode::conflict);
    const Alarm alarm = log_->open_alarms(1).value().at(0);
    EXPECT_EQ(alarm.person, "Sam");
    EXPECT_EQ(alarm.answered_ms, monday + 1);
}

/// A program that starts again continues the open alarm. Other channels, kinds and sources have their own alarms.
TEST_P(AlarmLogs, OneOpenAlarm) {
    const std::string source(300, 'x');  // Longer than the column.
    const AlarmChange start{AlarmKind::silence, source, true, monday};
    EXPECT_FALSE(record(1, {AlarmKind::silence, source, false, monday}));
    EXPECT_TRUE(record(1, start));
    EXPECT_FALSE(record(1, {AlarmKind::silence, source, true, monday + 5}));
    EXPECT_TRUE(record(2, start));
    EXPECT_TRUE(record(1, {AlarmKind::lost_link, source, true, monday}));
    EXPECT_TRUE(record(1, {AlarmKind::silence, "B", true, monday}));
    EXPECT_EQ(log_->open_alarms(1).value().size(), 3U);
    EXPECT_TRUE(record(1, {AlarmKind::silence, source, false, monday - 5}));
    EXPECT_EQ(log_->open_alarms(1).value().size(), 2U);
    EXPECT_EQ(log_->open_alarms(2).value().size(), 1U);
    EXPECT_EQ(log_->alarms(1, monday, monday + 1).value().at(0).ends_ms, monday);
    EXPECT_TRUE(record(1, {AlarmKind::silence, source, true, monday + 10}));
    EXPECT_EQ(log_->alarms(1, monday, monday + 11).value().size(), 4U);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, AlarmLogs, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
