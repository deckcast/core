// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/local_plan_store.hpp>

#include "db_test_util.hpp"
#include "server_env.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>

namespace {

using namespace dc::broadcast;
using dc::ErrorCode;
using dc::s64;

constexpr s64 start = 1'800'003'600;  // 2027-01-15 09:00.

/// Opens a store and stops the test when that fails.
std::unique_ptr<LocalPlanStore> open_store(const dc::db::Config& config, const char* origin) {
    auto store = LocalPlanStore::open(config, origin);
    EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
    return store.ok() ? std::move(store).value() : nullptr;
}

/// Gives the key of a save, or 0 after an error.
s64 key(const dc::Result<s64>& saved) {
    EXPECT_TRUE(saved.ok()) << (saved.ok() ? "" : saved.error().message);
    return saved.value_or(0);
}

/// Runs a test on one back end, with a channel, a daily show and a cancelled event.
class Plans : public dc::db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    Plans()
        : BackendTest({"broadcast_alarm", "broadcast_as_run", "broadcast_rundown_item", "broadcast_category_weight",
                       "broadcast_channel_rules", "broadcast_show_wheel", "broadcast_clock_slot",
                       "broadcast_clockwheel", "broadcast_show_change", "broadcast_show_time", "broadcast_show",
                       "broadcast_channel", "dc_schema_version", "dc_module_version", "dc_change"}) {}

    /// Opens the store and adds the rows.
    void SetUp() override {
        BackendTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        opened_ = open_store(config_, "air");
        ASSERT_NE(opened_, nullptr);
        store_ = opened_.get();
        channel_ = key(store_->save(Channel{0, ChannelKind::tv, "One", "+01:00"}));
        show_ = key(store_->save(Show{0, channel_, "Breakfast é", "Sam", "News and music.", 0xFF8800}));
        time_ = key(store_->save(ShowTime{0, show_, start, 3600, "FREQ=DAILY;COUNT=3", 2}));
        change_ = key(store_->save(
            ShowChange{0, time_, start + 86'400, ShowChangeKind::changed, start + 90'000, 1800, "Late", "Kim"}));
    }

    std::unique_ptr<LocalPlanStore> opened_;
    PlanStore* store_{nullptr};  ///< The tests use only the interface, as the programs do.
    ChannelId channel_{0};
    ShowId show_{0};
    ShowTimeId time_{0};
    ShowChangeId change_{0};
};

/// The plan has all the values that were written.
TEST_P(Plans, RoundTrip) {
    auto read = store_->plan(channel_);
    ASSERT_TRUE(read.ok()) << read.error().message;
    const ChannelPlan& p = read.value();
    EXPECT_EQ(p.channel.kind, ChannelKind::tv);
    EXPECT_EQ(p.channel.name, "One");
    EXPECT_EQ(p.channel.time_zone, "+01:00");
    ASSERT_EQ(p.shows.size(), 1U);
    EXPECT_EQ(p.shows[0].id, show_);
    EXPECT_EQ(p.shows[0].channel, channel_);
    EXPECT_EQ(p.shows[0].title, "Breakfast é");
    EXPECT_EQ(p.shows[0].host, "Sam");
    EXPECT_EQ(p.shows[0].description, "News and music.");
    EXPECT_EQ(p.shows[0].color, 0xFF8800U);
    ASSERT_EQ(p.times.size(), 1U);
    EXPECT_EQ(p.times[0].show, show_);
    EXPECT_EQ(p.times[0].starts_local_s, start);
    EXPECT_EQ(p.times[0].length_s, 3600);
    EXPECT_EQ(p.times[0].rule, "FREQ=DAILY;COUNT=3");
    EXPECT_EQ(p.times[0].priority, 2);
    ASSERT_EQ(p.changes.size(), 1U);
    EXPECT_EQ(p.changes[0].show_time, time_);
    EXPECT_EQ(p.changes[0].kind, ShowChangeKind::changed);
    EXPECT_EQ(p.changes[0].original_local_s, start + 86'400);
    EXPECT_EQ(p.changes[0].starts_local_s, start + 90'000);
    EXPECT_EQ(p.changes[0].length_s, 1800);
    EXPECT_EQ(p.changes[0].title, "Late");
    EXPECT_EQ(p.changes[0].host, "Kim");

    auto events = store_->instances(channel_, 0, (start + 10 * 86'400) * 1000);
    ASSERT_TRUE(events.ok()) << events.error().message;
    ASSERT_EQ(events.value().size(), 3U);
    EXPECT_EQ(events.value()[0].starts_ms, (start - 3600) * 1000);
    EXPECT_EQ(events.value()[1].title, "Late");
}

/// A save with a key changes the row. The parent of a row does not change.
TEST_P(Plans, Update) {
    EXPECT_EQ(key(store_->save(Channel{channel_, ChannelKind::radio, "Two", "UTC"})), channel_);
    EXPECT_EQ(key(store_->save(Show{show_, channel_, "Drive", "", "", 1})), show_);
    EXPECT_EQ(key(store_->save(ShowTime{time_, show_, start, 60, "", 0})), time_);
    EXPECT_EQ(key(store_->save(ShowChange{change_, time_, start, ShowChangeKind::cancelled, 0, 0, "", ""})), change_);
    const ChannelPlan p = store_->plan(channel_).value();
    EXPECT_EQ(p.channel.name, "Two");
    EXPECT_EQ(p.shows.at(0).title, "Drive");
    EXPECT_EQ(p.times.at(0).length_s, 60);
    EXPECT_EQ(p.changes.at(0).kind, ShowChangeKind::cancelled);

    const ChannelId other = key(store_->save(Channel{0, ChannelKind::radio, "Other", "UTC"}));
    EXPECT_EQ(store_->save(Show{show_, other, "Move", "", "", 0}).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->channels().value().size(), 2U);
    EXPECT_EQ(store_->channels().value()[0].name, "Other");  // In the order of the names.
    EXPECT_TRUE(store_->plan(other).value().shows.empty());
}

/// Rows that do not exist and events with two changes give an error.
TEST_P(Plans, MissingAndDouble) {
    EXPECT_EQ(store_->plan(999).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(Channel{999, ChannelKind::radio, "X", "UTC"}).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(Show{0, 999, "X", "", "", 0}).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(ShowTime{0, 999, 0, 60, "", 0}).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(ShowChange{0, 999, 0, ShowChangeKind::cancelled, 0, 0, "", ""}).error().code,
              ErrorCode::not_found);
    EXPECT_EQ(store_->save(ShowChange{0, time_, start + 86'400, ShowChangeKind::cancelled, 0, 0, "", ""}).error().code,
              ErrorCode::conflict);
    for (const PlanPart part : {PlanPart::channel, PlanPart::show, PlanPart::show_time, PlanPart::show_change}) {
        EXPECT_EQ(store_->remove(part, 999).error().code, ErrorCode::not_found);
    }
}

/// A row takes the rows below it with it.
TEST_P(Plans, Remove) {
    ASSERT_TRUE(store_->remove(PlanPart::show_change, change_).ok());
    EXPECT_TRUE(store_->plan(channel_).value().changes.empty());
    key(store_->save(ShowChange{0, time_, start, ShowChangeKind::cancelled, 0, 0, "", ""}));
    ASSERT_TRUE(store_->remove(PlanPart::show, show_).ok());
    const ChannelPlan p = store_->plan(channel_).value();
    EXPECT_TRUE(p.shows.empty());
    EXPECT_TRUE(p.times.empty());
    EXPECT_TRUE(p.changes.empty());
    ASSERT_TRUE(store_->remove(PlanPart::channel, channel_).ok());
    EXPECT_TRUE(store_->channels().value().empty());
}

/// Each write records one change of the channel, also for the rows below it. A write that fails records nothing.
TEST_P(Plans, ChangeLog) {
    const auto log = [&] {
        auto rows =
            opened_->connection().query("SELECT entity_id, change_type FROM dc_change WHERE module = 'broadcast'");
        return rows.ok() ? rows.value().rows.size() : 0U;
    };
    EXPECT_EQ(log(), 4U);
    EXPECT_FALSE(store_->save(ShowChange{0, time_, start + 86'400, ShowChangeKind::cancelled, 0, 0, "", ""}).ok());
    EXPECT_EQ(log(), 4U);
    ASSERT_TRUE(store_->remove(PlanPart::show_time, time_).ok());
    EXPECT_EQ(log(), 5U);
}

/// A clockwheel comes back with its slots in their order. When it is removed, nothing refers to it.
TEST_P(Plans, Clockwheels) {
    Clockwheel wheel{0, channel_, "Day", {}};
    ClockSlot slot{SlotKind::source, StartMode::hard, 5, 6, "", 0, ItemKind::graphic, "logo", "Logo"};
    wheel.slots = {slot,
                   {SlotKind::category, StartMode::soft, 0, 7, "Gold", 0, ItemKind::live, "", ""},
                   {SlotKind::item, StartMode::soft, 0, 8, "", 9, ItemKind::live, "", ""}};
    wheel.id = key(store_->save(wheel));
    key(store_->save(Clockwheel{0, channel_, "Night", {}}));
    const Clockwheel third{0, channel_, "Third", {slot}};
    key(store_->save(third));
    key(store_->save(Show{show_, channel_, "Breakfast", "", "", 0, wheel.id}));
    ChannelRules rules{channel_, {25, 1}, wheel.id, {1, 2, 3, 4}, {{"Gold", 2}, {"Power", 5}}};
    EXPECT_EQ(key(store_->save(rules)), channel_);
    rules.weights.pop_back();
    key(store_->save(rules));

    ChannelPlan p = store_->plan(channel_).value();
    ASSERT_EQ(p.clockwheels.size(), 3U);
    EXPECT_EQ(p.clockwheels[0].slots, wheel.slots);
    EXPECT_TRUE(p.clockwheels[1].slots.empty());
    EXPECT_EQ(p.clockwheels[2].slots, third.slots);
    EXPECT_EQ(p.shows.at(0).clockwheel, wheel.id);
    EXPECT_EQ(p.rules.rate, rules.rate);
    EXPECT_EQ(p.rules.separation, rules.separation);
    EXPECT_EQ(p.rules.weights, rules.weights);
    EXPECT_EQ(p.rules.clockwheel, wheel.id);

    const ChannelId other = key(store_->save(Channel{0, ChannelKind::radio, "Other", "UTC"}));
    EXPECT_EQ(store_->save(Show{0, other, "X", "", "", 0, wheel.id}).error().code, ErrorCode::not_found);
    EXPECT_TRUE(store_->plan(other).value().shows.empty());
    EXPECT_EQ(store_->plan(other).value().rules.separation, SeparationRules{});
    rules.channel = 999;
    EXPECT_EQ(store_->save(rules).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(Clockwheel{0, 999, "X", {}}).error().code, ErrorCode::not_found);

    ASSERT_TRUE(store_->remove(PlanPart::clockwheel, wheel.id).ok());
    p = store_->plan(channel_).value();
    EXPECT_EQ(p.clockwheels.size(), 2U);
    EXPECT_EQ(p.shows.at(0).clockwheel, 0);
    EXPECT_EQ(p.rules.clockwheel, 0);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Plans, dc::db::test::all_backends(), dc::db::test::backend_name);

/// The base class refuses bad values before a store sees them.
TEST(PlanChecks, BadValues) {
    auto store = open_store({}, "test");
    ASSERT_NE(store, nullptr);
    PlanStore& s = *store;
    const std::string long_text(201, 'x');
    const auto refused = [](const dc::Result<s64>& saved) {
        return !saved.ok() && saved.error().code == ErrorCode::invalid_argument;
    };
    EXPECT_TRUE(refused(s.save(Channel{0, ChannelKind::radio, "", "UTC"})));
    EXPECT_TRUE(refused(s.save(Channel{0, ChannelKind::radio, "FM", "No/Zone"})));
    EXPECT_TRUE(refused(s.save(Channel{0, ChannelKind::radio, long_text, "UTC"})));
    EXPECT_TRUE(refused(s.save(Show{0, 1, "", "", "", 0})));
    EXPECT_TRUE(refused(s.save(Show{0, 1, "A", "", std::string(2001, 'x'), 0})));
    EXPECT_TRUE(refused(s.save(ShowTime{0, 1, 0, 0, "", 0})));
    EXPECT_TRUE(refused(s.save(ShowTime{0, 1, 0, max_show_s + 1, "", 0})));
    EXPECT_TRUE(refused(s.save(ShowTime{0, 1, 0, 60, "FREQ=NEVER", 0})));
    EXPECT_TRUE(refused(s.save(ShowChange{0, 1, 0, ShowChangeKind::changed, 0, 0, "", ""})));
    ClockSlot slot;
    EXPECT_TRUE(refused(s.save(Clockwheel{0, 1, "", {}})));
    EXPECT_TRUE(refused(s.save(Clockwheel{0, 1, "A", {slot}})));  // No category.
    slot.category = "Gold";
    slot.start = StartMode::hard;
    EXPECT_TRUE(refused(s.save(Clockwheel{0, 1, "A", {slot, slot}})));  // Not in order.
    slot.offset_ms = 3'600'000;
    EXPECT_TRUE(refused(s.save(Clockwheel{0, 1, "A", {slot}})));
    slot = {SlotKind::source, StartMode::soft, 0, 1, "", 0, ItemKind::song, "", ""};
    EXPECT_TRUE(refused(s.save(Clockwheel{0, 1, "A", {slot}})));
    slot.item = ItemKind::live;
    slot.length_ms = 0;
    EXPECT_TRUE(refused(s.save(Clockwheel{0, 1, "A", {slot}})));
    EXPECT_TRUE(refused(s.save(ChannelRules{1, {0, 1}, 0, {}, {}})));
    EXPECT_TRUE(refused(s.save(ChannelRules{1, {}, 0, {-1, 0, 0, 0}, {}})));
    EXPECT_TRUE(refused(s.save(ChannelRules{1, {}, 0, {}, {{"", 1}}})));
    EXPECT_EQ(LocalPlanStore::open(nullptr, "test").error().code, ErrorCode::invalid_argument);
}

}  // namespace
