// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/emergency.hpp>
#include <deckcast/broadcast/emergency_log.hpp>
#include <deckcast/broadcast/reports.hpp>

#include "db_test_util.hpp"
#include "server_env.hpp"
#include "station.hpp"
#include "station_tables.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;

/// Makes an alert that came on monday and expires after one hour.
Alert alert(AlertLevel level, s64 after_ms = 0, AlertState state = AlertState::approved) {
    Alert a;
    a.id = after_ms + 1;
    a.channel = 1;
    a.level = level;
    a.event = "Flood";
    a.received_ms = monday + after_ms;
    a.expires_ms = monday + hour;
    a.state = state;
    return a;
}

/// Gives the key of the next alert, or 0.
AlertId next_id(const std::vector<Alert>& alerts, s64 now_ms = monday) {
    const Alert* const next = next_alert(alerts, now_ms);
    return next != nullptr ? next->id : 0;
}

/// The highest level goes first, and then the oldest alert.
TEST(Emergency, Priority) {
    using enum AlertLevel;
    EXPECT_EQ(next_id({}), 0);
    EXPECT_EQ(next_id({alert(test, 0), alert(warning, 2), alert(warning, 1), alert(watch, 3)}), 2);
    EXPECT_EQ(next_id({alert(warning, 0, AlertState::waiting), alert(test, 5)}), 6);
    EXPECT_EQ(next_id({alert(warning, 0)}, monday + hour), 0);  // Expired.
}

/// Only a national alert stops an alert on air.
TEST(Emergency, NationalStopsOthers) {
    using enum AlertLevel;
    const Alert on_air = alert(warning, 0, AlertState::on_air);
    EXPECT_EQ(next_id({on_air, alert(warning, 1)}), 0);
    EXPECT_EQ(next_id({on_air, alert(national, 1)}), 2);
    EXPECT_EQ(next_id({alert(national, 0, AlertState::on_air), alert(national, 1)}), 0);
}

/// An alert does not go back, and a cancelled alert does not go on air.
TEST(Emergency, States) {
    using enum AlertState;
    EXPECT_TRUE(can_change(waiting, approved));
    EXPECT_TRUE(can_change(refused, approved));
    EXPECT_TRUE(can_change(approved, on_air));
    EXPECT_TRUE(can_change(on_air, aired));
    EXPECT_TRUE(can_change(on_air, cancelled));
    EXPECT_FALSE(can_change(waiting, on_air));
    EXPECT_FALSE(can_change(cancelled, approved));
    EXPECT_FALSE(can_change(aired, cancelled));
    EXPECT_FALSE(can_change(on_air, refused));
    EXPECT_FALSE(can_change(approved, waiting));
    EXPECT_EQ(name_of(on_air), "on air");
    EXPECT_EQ(name_of(AlertLevel::national), "national");
    EXPECT_EQ(name_of(static_cast<AlertLevel>(99)), "unknown");
    EXPECT_EQ(name_of(static_cast<AlertState>(99)), "unknown");
}

/// Runs a test on one back end.
class AlertLogs : public StationTest {
protected:
    /// Opens the log.
    void SetUp() override {
        StationTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto log = AlertLog::open(config_, "air");
        ASSERT_TRUE(log.ok()) << log.error().message;
        log_ = std::move(log).value();
    }

    /// Receives an alert that must not fail.
    Alert receive(const Alert& a) {
        const auto done = log_->receive(a, rules_);
        EXPECT_TRUE(done.ok()) << (done.ok() ? "" : done.error().message);
        return done.value_or(Alert{});
    }

    AlertRules rules_;
    std::unique_ptr<AlertLog> log_;
};

/// A warning goes on air without a person, and the log keeps its times.
TEST_P(AlertLogs, FromTheDeviceToTheAir) {
    Alert a = alert(AlertLevel::warning);
    a.outside_id = "abc";
    a.area = "North é";
    a.text = "Go to a high place.";
    a.file = "alerts/1.wav";
    a.person = "Not from outside";
    Alert saved = receive(a);
    EXPECT_EQ(saved.state, AlertState::approved);
    EXPECT_EQ(receive(a), saved);  // A second device received it.
    EXPECT_EQ(log_->open_alerts(1, monday).value(), std::vector{saved});
    EXPECT_TRUE(log_->open_alerts(1, monday + hour).value().empty());

    ASSERT_TRUE(log_->change(saved.id, AlertState::on_air, "", monday + 5).ok());
    EXPECT_EQ(log_->open_alerts(1, monday + hour).value().size(), 1U);  // It is still on air.
    ASSERT_TRUE(log_->change(saved.id, AlertState::aired, "Sam", monday + 9).ok());
    EXPECT_EQ(log_->change(saved.id, AlertState::on_air, "", monday).error().code, ErrorCode::conflict);
    EXPECT_EQ(log_->change(saved.id + 1, AlertState::on_air, "", monday).error().code, ErrorCode::not_found);
    saved.state = AlertState::aired;
    saved.starts_ms = monday + 5;
    saved.ends_ms = monday + 9;
    saved.person = "Sam";
    saved.changed_ms = monday + 9;
    const auto all = log_->alerts(1, monday, monday + 1);
    EXPECT_EQ(all.value(), std::vector{saved});
    const dc::Report report = emergency_report({"FM", dc::TimeZone::utc(), monday, monday + day}, all.value());
    ASSERT_EQ(report.rows.size(), 1U);
    EXPECT_EQ(report.rows[0].size(), report.columns.size());
    EXPECT_EQ(report.rows[0][2], "Flood");
    EXPECT_EQ(report.rows[0][4], "aired");
    EXPECT_EQ(report.totals[1].value, "1");
}

/// A lower alert waits for a person. The state is not lost when an alert never was on air.
TEST_P(AlertLogs, WaitsForAPerson) {
    const Alert a = receive(alert(AlertLevel::watch));
    EXPECT_EQ(a.state, AlertState::waiting);
    ASSERT_TRUE(log_->change(a.id, AlertState::refused, "Sam", monday).ok());
    EXPECT_TRUE(log_->open_alerts(1, monday).value().empty());
    const Alert b = receive(alert(AlertLevel::watch));  // Without an outside key, each one is new.
    EXPECT_NE(b.id, a.id);
    ASSERT_TRUE(log_->change(b.id, AlertState::cancelled, "", monday).ok());
    const auto all = log_->alerts(1, monday, monday + 1).value();
    ASSERT_EQ(all.size(), 2U);
    EXPECT_EQ(all[1].starts_ms, 0);
    EXPECT_EQ(all[1].ends_ms, 0);
}

/// An alert needs an event and an expiry.
TEST_P(AlertLogs, Errors) {
    Alert a = alert(AlertLevel::warning);
    a.expires_ms = a.received_ms;
    EXPECT_EQ(log_->receive(a, rules_).error().code, ErrorCode::invalid_argument);
    a = alert(AlertLevel::warning);
    a.event.clear();
    EXPECT_EQ(log_->receive(a, rules_).error().code, ErrorCode::invalid_argument);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, AlertLogs, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
