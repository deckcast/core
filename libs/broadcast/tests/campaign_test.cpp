// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/campaign.hpp>
#include <deckcast/broadcast/campaign_store.hpp>
#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/broadcast/reports.hpp>

#include "station.hpp"
#include "station_tables.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;
using dc::TimeZone;
using dc::u8;
using dc::usize;

constexpr s64 first_day = monday / day;

/// Makes the library: adverts of 30 seconds with the keys 1 to 9, and one of 60 seconds with the key 10.
std::vector<MediaItem> adverts() {
    std::vector<MediaItem> out;
    for (int i = 1; i <= 10; ++i) {
        out.push_back({i, ItemKind::advert, "Spot " + std::to_string(i), "", "", "", i == 10 ? 60'000 : 30'000});
    }
    return out;
}

/// Makes a campaign of one week.
Campaign week(CampaignId id, std::vector<MediaId> media, s64 target) {
    Campaign c;
    c.id = id;
    c.channel = 1;
    c.name = "Campaign " + std::to_string(id);
    c.customer = "Customer " + std::to_string(id);
    c.from_day = first_day;
    c.to_day = first_day + 7;
    c.target_plays = target;
    c.adverts = std::move(media);
    return c;
}

/// Asks for adverts in a break of two minutes in each half hour of a time. Gives the plays in their order.
std::vector<std::pair<s64, MediaId>> plan(CampaignPlanner& planner, s64 from, s64 to) {
    std::vector<std::pair<s64, MediaId>> plays;
    for (s64 start = from; start < to; start += 30 * minute) {
        for (s64 at = start; at < start + 2 * minute;) {
            const auto media = planner.pick(at, start + 2 * minute - at);
            if (!media) {
                break;
            }
            plays.emplace_back(at, *media);
            at += *media == 10 ? 60'000 : 30'000;
        }
    }
    return plays;
}

/// Each campaign gets all its plays, and nearly the same number on each day.
TEST(CampaignPlanner, SpreadsThePlays) {
    CampaignPlanner planner({week(1, {1, 2}, 100), week(2, {3}, 21), week(3, {10}, 7)}, adverts(), TimeZone::utc());
    const auto plays = plan(planner, monday, monday + 8 * day);
    std::map<MediaId, s64> total;
    std::map<s64, s64> days;
    for (const auto& [at, media] : plays) {
        ++total[media];
        days[at / day] += media <= 2 ? 1 : 0;
    }
    EXPECT_EQ(total, (std::map<MediaId, s64>{{1, 50}, {2, 50}, {3, 21}, {10, 7}}));
    ASSERT_EQ(days.size(), 7U);
    for (const auto& [at, count] : days) {
        EXPECT_GE(count, 14);
        EXPECT_LE(count, 15);
    }
    // The three plays of the second campaign are eight hours apart.
    std::vector<s64> times;
    for (const auto& [at, media] : plays) {
        if (media == 3 && at < monday + day) {
            times.push_back(at);
        }
    }
    ASSERT_EQ(times.size(), 3U);
    EXPECT_NEAR(static_cast<double>(times[1] - times[0]), 8.0 * hour, 1.0 * hour);
}

/// The next days get the plays that a day lost, but not more than the limit of a day.
TEST(CampaignPlanner, CatchesUp) {
    Campaign c = week(1, {1}, 70);
    CampaignPlanner planner({c}, adverts(), TimeZone::utc());
    EXPECT_EQ(plan(planner, monday + day, monday + 8 * day).size(), 70U);
    c.max_per_day = 10;
    CampaignPlanner limited({c}, adverts(), TimeZone::utc());
    EXPECT_EQ(plan(limited, monday + day, monday + 8 * day).size(), 60U);
    CampaignPlanner again({c}, adverts(), TimeZone::utc());
    for (int i = 0; i < 68; ++i) {
        again.record(1, monday + i * minute);
    }
    EXPECT_EQ(plan(again, monday + day, monday + 8 * day).size(), 2U);
}

/// The days of the week, the hours, the gap and the time zone are limits.
TEST(CampaignPlanner, Limits) {
    Campaign c = week(1, {1}, 0);
    c.max_per_day = 100;
    c.weekdays = 0b0000110;  // Monday and Tuesday.
    c.from_s = 7 * 3600;
    c.to_s = 10 * 3600;
    c.min_gap_ms = hour;
    CampaignPlanner planner({c}, adverts(), TimeZone::find("+02:00").value());
    std::set<s64> times;
    for (const auto& [at, media] : plan(planner, monday - day, monday + 8 * day)) {
        times.insert((at - monday) / hour);
    }
    EXPECT_EQ(times, (std::set<s64>{5, 6, 7, 29, 30, 31}));

    c.paused = true;
    CampaignPlanner paused({c}, adverts(), TimeZone::utc());
    EXPECT_TRUE(plan(paused, monday, monday + 7 * day).empty());
    CampaignPlanner no_media({week(1, {99}, 10)}, adverts(), TimeZone::utc());
    EXPECT_TRUE(plan(no_media, monday, monday + 7 * day).empty());
    CampaignPlanner long_advert({week(1, {10}, 10)}, adverts(), TimeZone::utc());
    EXPECT_FALSE(long_advert.pick(monday, 59'999).has_value());
    EXPECT_EQ(long_advert.pick(monday, 60'000), 10);
}

/// Two adverts of one customer do not follow each other, and a higher priority is first.
TEST(CampaignPlanner, CustomersAndPriority) {
    Campaign a = week(1, {1}, 7000);
    Campaign b = week(2, {2}, 7000);
    b.customer = a.customer;
    Campaign other = week(3, {3}, 7);
    other.priority = 1;
    CampaignPlanner planner({a, b, other}, adverts(), TimeZone::utc());
    EXPECT_EQ(planner.pick(monday, minute), 3);
    const auto next = planner.pick(monday + 30'000, minute);
    ASSERT_TRUE(next.has_value());
    EXPECT_NE(next, 3);
    EXPECT_FALSE(planner.pick(monday + 60'000, minute).has_value());
    EXPECT_TRUE(planner.pick(monday + 10 * minute, minute).has_value());
}

/// A bad value has a message.
TEST(Campaign, Check) {
    const Campaign good = week(1, {1}, 10);
    EXPECT_TRUE(check(good).ok());
    const auto refused = [&good](auto change) {
        Campaign c = good;
        change(c);
        const auto checked = check(c);
        return !checked.ok() && checked.error().code == ErrorCode::invalid_argument;
    };
    EXPECT_TRUE(refused([](Campaign& c) { c.name.clear(); }));
    EXPECT_TRUE(refused([](Campaign& c) { c.to_day = c.from_day; }));
    EXPECT_TRUE(refused([](Campaign& c) { c.to_day = c.from_day + 10'000; }));
    EXPECT_TRUE(refused([](Campaign& c) { c.weekdays = 0x80; }));
    EXPECT_TRUE(refused([](Campaign& c) { c.to_s = 90'000; }));
    EXPECT_TRUE(refused([](Campaign& c) { c.min_gap_ms = -1; }));
    EXPECT_TRUE(refused([](Campaign& c) { c.target_plays = 0; }));
    EXPECT_TRUE(refused([](Campaign& c) { c.adverts.clear(); }));
}

/// The breaks of a rundown get the adverts of the campaigns, and the category fills the time that is left.
TEST(Campaign, FillsTheBreaks) {
    auto opened = LocalPlanStore::open(dc::db::Config{}, "test").value();
    const ChannelId channel = save_station(*opened);
    auto media = library();
    for (const MediaItem& item : adverts()) {
        media.push_back(item);
        media.back().id += 7000;
    }
    CampaignPlanner planner({week(1, {7001}, 14), week(2, {7002, 7003}, 28)}, media, TimeZone::utc());
    RundownMaker maker(opened->plan(channel).value(), media);
    maker.set_spots(&planner, "Adverts");
    const auto rundown = maker.make(monday, monday + day);
    ASSERT_TRUE(rundown.ok()) << rundown.error().message;
    expect_continuous(rundown.value());
    usize spots = 0;
    usize house = 0;
    for (const RundownItem& item : rundown.value().items) {
        spots += item.media > 7000 && item.media < 7100 ? 1U : 0U;
        house += item.media >= 6000 && item.media < 6100 ? 1U : 0U;
        if (item.media > 7000 && item.media < 7100) {
            EXPECT_EQ(item.ends_ms - item.starts_ms, 30'000);
        }
    }
    EXPECT_EQ(spots, 6U);
    EXPECT_GT(house, 0U);
}

/// The report has the target and what is left. A cut advert is not a play for the target.
TEST(Campaign, Report) {
    const std::vector campaigns{week(1, {1, 2}, 10), week(2, {1}, 5)};
    std::vector<AsRunEntry> log(4);
    for (usize i = 0; i < log.size(); ++i) {
        log[i].kind = ItemKind::advert;
        log[i].media = 1;
        log[i].starts_ms = monday + static_cast<s64>(i) * hour;
        log[i].ends_ms = log[i].starts_ms + 30'000;
    }
    log[1].state = AsRunState::cut;
    log[2].state = AsRunState::skipped;
    log[3].starts_ms = monday - 1;  // Before the campaign.
    const dc::Report report = campaign_report({"FM", TimeZone::utc(), monday, monday + day}, campaigns, log);
    ASSERT_EQ(report.rows.size(), 2U);
    EXPECT_EQ(report.rows[0], (std::vector<std::string>{"Campaign 1", "Customer 1", "2027-03-15", "2027-03-21", "10",
                                                        "1", "1", "9", "1:00"}));
    EXPECT_EQ(report.rows[1][5], "0");
}

/// Runs a test on one back end, with a channel.
class Campaigns : public StationTest {
protected:
    /// Opens the store and adds a channel.
    void SetUp() override {
        StationTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto store = CampaignStore::open(config_, "air");
        ASSERT_TRUE(store.ok()) << store.error().message;
        store_ = std::move(store).value();
        ASSERT_TRUE(store_->connection()
                        .run("INSERT INTO broadcast_channel (kind, channel_name, time_zone) VALUES (0, 'FM', 'UTC')")
                        .ok());
        channel_ = store_->connection().last_insert_id();
    }

    std::unique_ptr<CampaignStore> store_;
    ChannelId channel_{0};
};

/// All the values come back, and a change replaces them.
TEST_P(Campaigns, SaveAndRead) {
    Campaign c = week(0, {3, 1, 2}, 100);
    c.channel = channel_;
    c.weekdays = 0b0111110;
    c.from_s = 3600;
    c.to_s = 7200;
    c.max_per_day = 20;
    c.min_gap_ms = hour;
    c.priority = -2;
    c.paused = true;
    c.id = key(store_->save(c));
    ASSERT_NE(c.id, 0);
    EXPECT_EQ(store_->campaigns(channel_, first_day + 6, first_day + 7).value(), std::vector{c});
    EXPECT_TRUE(store_->campaigns(channel_, first_day + 7, first_day + 9).value().empty());
    EXPECT_TRUE(store_->campaigns(channel_, first_day - 9, first_day).value().empty());

    c.name = "New é";
    c.paused = false;
    c.adverts = {5};
    EXPECT_EQ(key(store_->save(c)), c.id);
    EXPECT_EQ(store_->campaigns(channel_, first_day, first_day + 1).value(), std::vector{c});
    ASSERT_TRUE(store_->remove(c.id).ok());
    EXPECT_TRUE(store_->campaigns(channel_, first_day, first_day + 1).value().empty());
    EXPECT_EQ(store_->remove(c.id).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(c).error().code, ErrorCode::not_found);
    c.id = 0;
    c.channel = channel_ + 1;
    EXPECT_EQ(store_->save(c).error().code, ErrorCode::not_found);
    c.name.clear();
    EXPECT_EQ(store_->save(c).error().code, ErrorCode::invalid_argument);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Campaigns, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
