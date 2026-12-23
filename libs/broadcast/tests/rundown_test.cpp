// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/rundown.hpp>

#include "station.hpp"

#include <deckcast/base/time_zone.hpp>
#include <deckcast/broadcast/local_plan_store.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::s64;
using dc::usize;

/// Opens a store in memory.
std::unique_ptr<LocalPlanStore> open_store(const char* origin) {
    auto store = LocalPlanStore::open(dc::db::Config{}, origin);
    EXPECT_TRUE(store.ok());
    return std::move(store).value();
}

/// Makes a rundown and stops the test when that fails.
Rundown make(RundownMaker& maker, s64 from, s64 to) {
    auto made = maker.make(from, to);
    EXPECT_TRUE(made.ok()) << (made.ok() ? "" : made.error().message);
    return made.ok() ? std::move(made).value() : Rundown{};
}

/// Makes a plan with one clockwheel for each hour and no show.
ChannelPlan simple_plan(std::vector<ClockSlot> slots) {
    ChannelPlan plan;
    plan.channel = {1, ChannelKind::radio, "FM", "UTC"};
    plan.clockwheels.push_back({1, 1, "Wheel", std::move(slots)});
    plan.rules.channel = 1;
    plan.rules.clockwheel = 1;
    return plan;
}

/// Makes a slot with a live source.
ClockSlot live(const char* source, s64 length) {
    ClockSlot slot;
    slot.kind = SlotKind::source;
    slot.source = source;
    slot.length_ms = length;
    return slot;
}

/// The check of the kit step: Air alone and Backline make the same rundown from the same plan. The two databases have
/// different keys, and the two libraries have a different order.
TEST(Rundown, TwoProgramsMakeTheSame) {
    auto air = open_store("air");
    auto backline = open_store("backline");

    PlanStore& other = *backline;
    key(other.save(Channel{0, ChannelKind::tv, "Other channel", "UTC"}));
    const char* zone = dc::has_time_zone_database() ? "Europe/London" : "UTC";
    const ChannelId a = save_station(*air, zone);
    const ChannelId b = save_station(*backline, zone);
    ASSERT_NE(a, b);

    auto turned = library();
    std::reverse(turned.begin(), turned.end());
    RundownMaker first(air->plan(a).value(), library());
    RundownMaker second(backline->plan(b).value(), turned);
    const Rundown one = make(first, monday, monday + 14 * day);
    const Rundown two = make(second, monday, monday + 14 * day);
    expect_continuous(one);
    ASSERT_EQ(one.items.size(), two.items.size());
    for (usize i = 0; i < one.items.size(); ++i) {
        RundownItem x = one.items[i];
        RundownItem y = two.items[i];
        x.show = y.show = x.show_time = y.show_time = 0;
        ASSERT_EQ(x, y) << i;
    }
}

/// Two calls continue each other, and a new maker continues with the items that are already there.
TEST(Rundown, PartsAreTheSameAsTheWhole) {
    auto store = open_store("air");
    const ChannelPlan plan = store->plan(save_station(*store)).value();
    RundownMaker whole(plan, library());
    RundownMaker parts(plan, library());
    const Rundown all = make(whole, monday, monday + day);
    std::vector<RundownItem> joined = make(parts, monday, monday + 5 * hour).items;
    const Rundown middle = make(parts, monday + 5 * hour, monday + 13 * hour);
    joined.insert(joined.end(), middle.items.begin(), middle.items.end());
    RundownMaker restarted(plan, library());
    restarted.record(joined);
    const Rundown rest = make(restarted, monday + 13 * hour, monday + day);
    joined.insert(joined.end(), rest.items.begin(), rest.items.end());
    ASSERT_EQ(joined.size(), all.items.size());
    for (usize i = 0; i < joined.size(); ++i) {
        EXPECT_EQ(joined[i].media, all.items[i].media);
        EXPECT_EQ(joined[i].starts_ms, all.items[i].starts_ms);
    }
}

/// The hard slots start at their time in each hour. The songs obey the rules, and all the adverts have a place.
TEST(Rundown, HoursOfTheDay) {
    auto store = open_store("air");
    RundownMaker maker(store->plan(save_station(*store)).value(), library());
    const Rundown r = make(maker, monday + 10 * hour, monday + day);
    expect_continuous(r);
    EXPECT_TRUE(r.problems.empty());
    std::map<s64, int> news;
    std::map<s64, int> adverts;
    std::map<MediaId, s64> last_song;
    std::map<std::string, s64> last_artist;
    for (const RundownItem& i : r.items) {
        const s64 into = i.starts_ms % hour;
        const s64 h = i.starts_ms / hour;
        if (i.kind == ItemKind::program) {
            EXPECT_EQ(into, 0);
            EXPECT_EQ(i.start, StartMode::hard);
            ++news[h];
        }
        if (i.kind == ItemKind::advert) {
            ++adverts[h];
        }
        if (i.kind == ItemKind::song) {
            if (last_song.contains(i.media)) {
                EXPECT_GE(i.starts_ms - last_song[i.media], 6 * hour);
            }
            if (last_artist.contains(i.artist)) {
                EXPECT_GE(i.starts_ms - last_artist[i.artist], 45 * minute);
            }
            last_song[i.media] = i.starts_ms;
            last_artist[i.artist] = i.starts_ms;
        }
    }
    EXPECT_EQ(news.size(), 14U);
    for (s64 h = monday / hour + 10; h < monday / hour + 24; ++h) {
        EXPECT_EQ(news[h], 1);
        EXPECT_EQ(adverts[h], 8) << h;
    }
}

/// A show starts at its time in the middle of an hour, and has its own clockwheel.
TEST(Rundown, ShowStartsInTheHour) {
    auto store = open_store("air");
    RundownMaker maker(store->plan(save_station(*store)).value(), library());
    const Rundown r = make(maker, monday + 7 * hour, monday + 10 * hour);
    expect_continuous(r);
    const auto first = std::find_if(r.items.begin(), r.items.end(), [](const auto& i) { return i.show != 0; });
    ASSERT_NE(first, r.items.end());
    EXPECT_EQ(first->starts_ms, monday + 7 * hour + 30 * minute);
    EXPECT_EQ(first->start, StartMode::hard);
    for (const RundownItem& i : r.items) {
        const bool in_show = i.starts_ms >= monday + 7 * hour + 30 * minute && i.show != 0;
        EXPECT_EQ(in_show, i.show_time != 0);
        if (in_show) {
            EXPECT_EQ(i.kind, ItemKind::song);  // Its clockwheel has only songs.
        }
    }
    // The hour of the channel continues with the slots after the end of the show.
    const auto after = std::find_if(first, r.items.end(), [](const auto& i) { return i.show == 0; });
    ASSERT_NE(after, r.items.end());
    EXPECT_NE(after->kind, ItemKind::program);
}

/// The slots that are not songs keep their place when songs are too long. A hard start cuts.
TEST(Rundown, NeededSlotsBeforeSongs) {
    ClockSlot hard = live("Network", 10 * minute);
    hard.start = StartMode::hard;
    hard.offset_ms = 20 * minute;
    std::vector<ClockSlot> slots(10, pick("Long"));
    slots.push_back(live("Weather", 4 * minute));
    slots.push_back(hard);
    std::vector<MediaItem> media;
    for (int i = 1; i < 60; ++i) {
        media.push_back({i, ItemKind::song, "S" + std::to_string(i), "A" + std::to_string(i), "", "Long", 7 * minute});
    }
    RundownMaker maker(simple_plan(slots), media);
    const Rundown r = make(maker, monday, monday + hour);
    ASSERT_GE(r.items.size(), 5U);
    EXPECT_EQ(r.items[2].source, "Weather");
    EXPECT_EQ(r.items[2].starts_ms, monday + 14 * minute);
    EXPECT_EQ(r.items[3].kind, ItemKind::song);  // It fills 2 minutes, and the hard start cuts it.
    EXPECT_EQ(r.items[3].ends_ms, monday + 20 * minute);
    EXPECT_EQ(r.items[4].source, "Network");
    EXPECT_EQ(r.items[4].starts_ms, monday + 20 * minute);
    EXPECT_TRUE(r.problems.empty());
}

/// A person sees each part of the rundown that is not correct.
TEST(Rundown, Problems) {
    ClockSlot missing;
    missing.kind = SlotKind::item;
    missing.media = 77;
    ClockSlot late = live("Late", 20 * minute);
    ClockSlot hard = live("Network", 30 * minute);
    hard.start = StartMode::hard;
    hard.offset_ms = 20 * minute;
    ClockSlot adverts = pick("None");
    adverts.kind = SlotKind::fill;
    RundownMaker maker(simple_plan({missing, late, live("Lost", minute), hard, adverts}), {});
    const Rundown r = make(maker, monday, monday + hour);
    ASSERT_EQ(r.items.size(), 2U);
    ASSERT_EQ(r.problems.size(), 4U);
    EXPECT_EQ(r.problems[0].kind, RundownProblemKind::no_media);
    EXPECT_EQ(r.problems[0].detail, "77");
    EXPECT_EQ(r.problems[1].kind, RundownProblemKind::no_time);
    EXPECT_EQ(r.problems[1].detail, "Lost");
    EXPECT_EQ(r.problems[2].kind, RundownProblemKind::no_media);
    EXPECT_EQ(r.problems[2].detail, "None");
    EXPECT_EQ(r.problems[3].kind, RundownProblemKind::gap);
    EXPECT_EQ(r.problems[3].from_ms, monday + 50 * minute);
    EXPECT_EQ(r.problems[3].to_ms, monday + hour);

    // One song: it repeats, and the rundown tells it.
    RundownMaker one(simple_plan({}), {{1, ItemKind::song, "Only", "A", "", "C", 20 * minute}});
    const Rundown again = make(one, monday, monday + hour);
    EXPECT_EQ(again.items.size(), 3U);
    ASSERT_EQ(again.problems.size(), 2U);
    EXPECT_EQ(again.problems[0].kind, RundownProblemKind::repeat);
}

/// Values that are not valid give an error. The hours are complete.
TEST(Rundown, TimeSpan) {
    RundownMaker maker(simple_plan({}), library());
    EXPECT_FALSE(maker.make(monday, monday).ok());
    EXPECT_FALSE(maker.make(monday, monday + 32 * day).ok());
    const Rundown r = make(maker, monday + 5, monday + hour + 1);
    EXPECT_EQ(r.from_ms, monday);
    EXPECT_EQ(r.to_ms, monday + 2 * hour);
    ChannelPlan bad = simple_plan({});
    bad.channel.time_zone = "No/Zone";
    EXPECT_FALSE(RundownMaker(bad, {}).make(monday, monday + hour).ok());
}

/// The two days when the clocks change have 23 and 25 hours, each with one news.
TEST(Rundown, ClockChanges) {
    if (!dc::has_time_zone_database()) {
        GTEST_SKIP() << "No time zones.";
    }
    auto store = open_store("air");
    const ChannelPlan plan = store->plan(save_station(*store, "Europe/London")).value();
    const auto zone = dc::TimeZone::find("Europe/London").value();
    for (const auto& [date, hours] : {std::pair{"2027-03-28", 23}, std::pair{"2027-10-31", 25}}) {
        const s64 local_s = std::string(date) == "2027-03-28" ? 1'806'192'000 : 1'824'940'800;
        const s64 from = zone.to_utc_s(local_s) * 1000;
        const s64 to = zone.to_utc_s(local_s + 86'400) * 1000;
        ASSERT_EQ(to - from, hours * hour) << date;
        RundownMaker maker(plan, library());
        const Rundown r = make(maker, from, to);
        expect_continuous(r);
        EXPECT_EQ(
            std::count_if(r.items.begin(), r.items.end(), [](const auto& i) { return i.kind == ItemKind::program; }),
            hours);
    }
}

/// A TV channel at 30000/1001 frames in one second: each start is a frame, and 24 hours of clips do not drift.
TEST(Rundown, FramesOfTv) {
    const TickRate ntsc{30'000, 1001};
    ClockSlot clip;
    clip.kind = SlotKind::item;
    clip.media = 1;
    ClockSlot name;
    name.kind = SlotKind::source;
    name.item = ItemKind::graphic;
    name.source = "lower-third";
    name.offset_ms = 5005;
    name.length_ms = 4004;
    ChannelPlan plan = simple_plan({clip, name});
    plan.rules.rate = ntsc;
    // 899 frames, and a song of 1 hour that fills the rest.
    RundownMaker maker(plan, {{1, ItemKind::program, "Clip", "", "", "", ntsc.to_ms(899)}});
    const Rundown r = make(maker, monday, monday + day);
    ASSERT_EQ(r.items.size(), 48U);
    for (usize i = 0; i < r.items.size(); i += 2) {
        const RundownItem& item = r.items[i];
        const s64 frame = ntsc.to_tick(item.starts_ms);
        EXPECT_EQ(ntsc.to_ms(frame), item.starts_ms);
        EXPECT_EQ(ntsc.to_tick(item.ends_ms) - frame, 899);
        EXPECT_LT(item.starts_ms - (monday + static_cast<s64>(i / 2) * hour), 34);
        const RundownItem& graphic = r.items[i + 1];
        EXPECT_TRUE(graphic.secondary());
        EXPECT_EQ(ntsc.to_tick(graphic.starts_ms) - frame, 150);
        EXPECT_EQ(ntsc.to_tick(graphic.ends_ms) - ntsc.to_tick(graphic.starts_ms), 120);
    }
}

/// Each frame of the usual rates has its own time.
TEST(TickRate, FramesAndTimes) {
    for (const TickRate rate : {TickRate{}, TickRate{25, 1}, TickRate{24'000, 1001}, TickRate{30'000, 1001},
                                TickRate{60'000, 1001}, TickRate{50, 1}}) {
        ASSERT_TRUE(rate.valid());
        const s64 first = rate.to_tick(monday);
        for (s64 tick = first; tick < first + 5000; ++tick) {
            ASSERT_EQ(rate.to_tick(rate.to_ms(tick)), tick);
        }
    }
    EXPECT_FALSE((TickRate{0, 1}.valid()));
    EXPECT_FALSE((TickRate{25, 0}.valid()));
    EXPECT_FALSE((TickRate{2000, 1}.valid()));
    EXPECT_EQ((TickRate{25, 1}.ticks(1000)), 25);
    EXPECT_EQ((TickRate{25, 1}.ticks(59)), 1);
    EXPECT_EQ((TickRate{25, 1}.ticks(61)), 2);
}

}  // namespace
