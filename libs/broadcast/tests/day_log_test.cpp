// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/day_log.hpp>

#include "db_test_util.hpp"
#include "server_env.hpp"
#include "station.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>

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
using dc::usize;

/// Runs a test on one back end, with a station and its log in one database.
class Logs : public dc::db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    Logs()
        : BackendTest({"broadcast_alarm", "broadcast_as_run", "broadcast_rundown_item", "broadcast_category_weight",
                       "broadcast_channel_rules", "broadcast_show_wheel", "broadcast_clock_slot",
                       "broadcast_clockwheel", "broadcast_show_change", "broadcast_show_time", "broadcast_show",
                       "broadcast_channel", "dc_schema_version", "dc_module_version", "dc_change"}) {}

    /// Opens the log and adds a channel.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto log = DayLog::open(config_, "air");
        ASSERT_TRUE(log.ok()) << log.error().message;
        log_ = std::move(log).value();
        ASSERT_TRUE(log_->connection()
                        .run("INSERT INTO broadcast_channel (kind, channel_name, time_zone) VALUES (0, 'FM', 'UTC')")
                        .ok());
        channel_ = log_->connection().last_insert_id();
    }

    /// Makes a rundown with a song in each minute.
    static Rundown minutes(s64 from, s64 to, const std::string& title) {
        Rundown r;
        r.from_ms = from;
        r.to_ms = to;
        for (s64 at = from; at < to; at += minute) {
            r.items.push_back(
                {0, ItemKind::song, StartMode::soft, at, at + minute, 1, 2, 3, title, "Artist", "Album", ""});
        }
        return r;
    }

    std::unique_ptr<DayLog> log_;
    ChannelId channel_{0};
};

/// All the values of an item come back. A second save replaces only its own time.
TEST_P(Logs, Rundown) {
    ASSERT_TRUE(log_->save(channel_, minutes(monday, monday + hour, "Old")).ok());
    ASSERT_TRUE(log_->save(channel_, minutes(monday + hour, monday + 2 * hour, "Later")).ok());
    ::dc::broadcast::Rundown late = minutes(monday, monday + hour, "New é");
    late.items[1].kind = ItemKind::graphic;
    late.items[1].starts_ms = late.items[0].starts_ms;
    late.items[1].source = "logo";
    late.items[2].start = StartMode::hard;
    ASSERT_TRUE(log_->save(channel_, late).ok());
    auto read = log_->rundown(channel_, monday, monday + 2 * hour);
    ASSERT_TRUE(read.ok()) << read.error().message;
    ASSERT_EQ(read.value().size(), 120U);
    for (usize i = 0; i < 60; ++i) {
        RundownItem item = read.value()[i];
        EXPECT_NE(std::exchange(item.id, 0), 0);
        EXPECT_EQ(item, late.items[i]);
    }
    EXPECT_EQ(read.value()[60].title, "Later");
    EXPECT_EQ(log_->rundown(channel_, monday + minute, monday + 3 * minute).value().size(), 1U);
    EXPECT_EQ(log_->save(999, late).error().code, ErrorCode::not_found);
}

/// All the values of an entry come back. The log stays when the channel is gone.
TEST_P(Logs, AsRun) {
    AsRunEntry e;
    e.kind = ItemKind::live;
    e.state = AsRunState::cut;
    e.planned_ms = monday;
    e.starts_ms = monday + 5;
    e.ends_ms = monday + 50;
    e.show = 1;
    e.show_time = 2;
    e.media = 3;
    e.title = "Title";
    e.artist = "Artist";
    e.album = "Album";
    e.source = "Studio 1";
    e.person = "Sam";
    e.listeners = 120;
    AsRunEntry before;
    before.starts_ms = monday;
    before.title = std::string(199, 'x') + "é";  // One byte too long, in the middle of a character.
    ASSERT_TRUE(log_->append(channel_, std::vector{e, before}).ok());
    ASSERT_TRUE(log_->append(channel_, {}).ok());
    ASSERT_TRUE(log_->connection().run("DELETE FROM broadcast_channel WHERE id = ?", {channel_}).ok());
    auto read = log_->as_run(channel_, monday, monday + 6);
    ASSERT_TRUE(read.ok()) << read.error().message;
    ASSERT_EQ(read.value().size(), 2U);
    EXPECT_EQ(read.value()[0].title, std::string(199, 'x'));
    EXPECT_EQ(read.value()[0].listeners, -1);
    e.id = read.value()[1].id;
    EXPECT_EQ(read.value()[1], e);
    EXPECT_EQ(log_->as_run(channel_, monday, monday + 5).value().size(), 1U);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Logs, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
