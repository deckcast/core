// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/rundown_edit.hpp>

#include "station.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;
using dc::usize;

constexpr TickRate ms_rate{};

/// Makes an item. The times are in minutes.
RundownItem item(const char* title, ItemKind kind, StartMode start, s64 from, s64 to, MediaId media = 0) {
    RundownItem out;
    out.kind = kind;
    out.start = start;
    out.starts_ms = from * minute;
    out.ends_ms = to * minute;
    out.media = media;
    out.title = title;
    return out;
}

/// An hour: four songs of 4 minutes, the last one cut by the news, then two songs.
std::vector<RundownItem> hour_items() {
    using enum ItemKind;
    using enum StartMode;
    return {item("A", song, soft, 0, 4, 1),   item("Name", graphic, soft, 1, 2),  item("B", song, soft, 4, 8, 2),
            item("C", song, soft, 8, 10, 3),  item("Logo", graphic, soft, 8, 10), item("News", program, hard, 10, 13),
            item("D", song, soft, 13, 17, 4), item("E", song, soft, 17, 21, 5)};
}

/// The library of the songs.
std::vector<MediaItem> songs() {
    std::vector<MediaItem> out;
    for (s64 id = 1; id <= 5; ++id) {
        MediaItem song;
        song.id = id;
        song.length_ms = 4 * minute;
        out.push_back(song);
    }
    return out;
}

/// Writes the titles with the start and the end in minutes.
std::string text(const std::vector<RundownItem>& items) {
    std::string out;
    for (const RundownItem& i : items) {
        out += i.title + " " + std::to_string(i.starts_ms / minute) + "-" + std::to_string(i.ends_ms / minute) + ", ";
    }
    return out;
}

/// Gives new times in the time from 0 to 21 minutes.
dc::Result<Retimed> change(std::vector<RundownItem> items, usize first, bool hard_end = false) {
    return retime(std::move(items), first, ms_rate, songs(), {0, 21 * minute, hard_end});
}

/// Checks that a rundown without a change keeps its times. C stays cut, because the news is hard.
TEST(RundownEdit, KeepsTheTimes) {
    const auto same = change(hour_items(), 0);
    ASSERT_TRUE(same.ok());
    EXPECT_EQ(same.value().items, hour_items());
    EXPECT_TRUE(same.value().left_out.empty());
}

/// Checks that soft items move up, that a cut song gets its length back, and that the hard item stays.
TEST(RundownEdit, MovesTheSoftItems) {
    auto items = hour_items();
    items.erase(items.begin() + 2);
    const auto done = change(items, 2);
    ASSERT_TRUE(done.ok());
    EXPECT_EQ(text(done.value().items), "A 0-4, Name 1-2, C 4-8, Logo 4-8, News 10-13, D 13-17, E 17-21, ");
    const auto gaps = find_gaps(done.value().items);
    ASSERT_EQ(gaps.size(), 1U);
    EXPECT_EQ(gaps[0].from_ms, 8 * minute);
    EXPECT_EQ(gaps[0].to_ms, 10 * minute);
}

/// Checks the first item: a soft one starts at the start of the time.
TEST(RundownEdit, RemovesTheFirstItem) {
    auto items = hour_items();
    items.erase(items.begin(), items.begin() + 2);
    const auto done = change(items, 0);
    ASSERT_TRUE(done.ok());
    EXPECT_EQ(text(done.value().items), "B 0-4, C 4-8, Logo 4-8, News 10-13, D 13-17, E 17-21, ");
}

/// Checks that a song without time is left out with its graphic, before a hard start and at the end.
TEST(RundownEdit, LeavesOutSongs) {
    auto items = hour_items();
    items.insert(items.begin() + 2, item("Live", ItemKind::live, StartMode::soft, 0, 5));
    items.push_back(item("F", ItemKind::song, StartMode::soft, 0, 4));
    const auto done = change(items, 2);
    ASSERT_TRUE(done.ok());
    EXPECT_EQ(text(done.value().items), "A 0-4, Name 1-2, Live 4-9, B 9-10, News 10-13, D 13-17, E 17-21, ");
    ASSERT_EQ(done.value().left_out.size(), 2U);
    EXPECT_EQ(done.value().left_out[0].title, "C");
    EXPECT_EQ(done.value().left_out[1].title, "F");
}

/// Checks that an item that is not a song is never left out.
TEST(RundownEdit, RefusesAnItemWithoutTime) {
    auto items = hour_items();
    items.insert(items.begin() + 2, item("Long", ItemKind::live, StartMode::soft, 0, 6));
    items.insert(items.begin() + 3, item("Advert", ItemKind::advert, StartMode::soft, 0, 1));
    const auto done = change(items, 2);
    ASSERT_FALSE(done.ok());
    EXPECT_EQ(done.error().code, ErrorCode::conflict);
    EXPECT_EQ(done.error().message, "\"Advert\" has no time before News.");
}

/// Checks that an item that a person makes hard cuts the item before it, which is before the change.
TEST(RundownEdit, CutsWithANewHardStart) {
    auto items = hour_items();
    items[2].start = StartMode::hard;
    items[2].starts_ms = 2 * minute;
    items[2].ends_ms = 6 * minute;
    const auto done = change(items, 2);
    ASSERT_TRUE(done.ok());
    EXPECT_EQ(text(done.value().items), "A 0-2, Name 1-2, B 2-6, C 6-10, Logo 6-10, News 10-13, D 13-17, E 17-21, ");
}

/// Checks the end that a next rundown gives.
TEST(RundownEdit, EndsAtTheNextRundown) {
    auto items = hour_items();
    items.insert(items.begin() + 6, item("Live", ItemKind::live, StartMode::soft, 0, 1));
    const auto soft = change(items, 6);
    ASSERT_TRUE(soft.ok());
    EXPECT_EQ(soft.value().items.back().ends_ms, 22 * minute);
    const auto hard = change(items, 6, true);
    ASSERT_TRUE(hard.ok());
    EXPECT_EQ(hard.value().items.back().ends_ms, 21 * minute);
}

/// Checks that a hard item goes to the place of its time, and not after the selected item.
TEST(RundownEdit, PlacesAHardItemByItsTime) {
    auto items = hour_items();
    const usize first = insert_item(items, item("Live", ItemKind::live, StartMode::hard, 17, 19), 1);
    EXPECT_EQ(first, 7U);
    const auto done = change(items, first);
    ASSERT_TRUE(done.ok());
    EXPECT_EQ(text(done.value().items),
              "A 0-4, Name 1-2, B 4-8, C 8-10, Logo 8-10, News 10-13, D 13-17, Live 17-19, E 19-23, ");

    RundownItem news = items[5];
    news.starts_ms = 4 * minute;
    news.ends_ms = 7 * minute;
    EXPECT_EQ(replace_item(items, news, 5), 2U);
    EXPECT_EQ(items[2].title, "News");
}

/// Checks that the graphics go with their item.
TEST(RundownEdit, KeepsTheGraphicsWithTheItem) {
    auto items = hour_items();
    EXPECT_EQ(move_item(items, 3, true).value(), 2U);
    EXPECT_EQ(items[3].title, "Logo");
    EXPECT_EQ(move_item(items, 0, true).value(), 0U);
    EXPECT_EQ(items[0].title, "A");
    EXPECT_EQ(move_item(items, items.size() - 1, false).value(), items.size() - 1);
    EXPECT_EQ(move_item(items, 0, false).value(), 0U);
    EXPECT_EQ(items[1].title, "Logo");
    EXPECT_EQ(items[3].title, "Name");
    EXPECT_EQ(remove_item(items, 2), 2U);
    EXPECT_EQ(items[2].title, "B");

    items = hour_items();
    EXPECT_EQ(insert_item(items, item("Bug", ItemKind::graphic, StartMode::soft, 0, 60), 4), 6U);
    EXPECT_EQ(items[4].title, "Bug");
    EXPECT_EQ(items[4].starts_ms, 8 * minute);
    EXPECT_EQ(items[4].ends_ms, 10 * minute);

    items = hour_items();
    RundownItem longer = items[3];
    longer.ends_ms = 11 * minute;
    EXPECT_EQ(replace_item(items, longer, 3), 3U);
    EXPECT_EQ(items[4].ends_ms, 11 * minute);
}

/// Checks that no item goes before a hard start that has no free time before it.
TEST(RundownEdit, KeepsTheItemsAfterAHardStart) {
    auto items = hour_items();
    EXPECT_FALSE(move_item(items, 6, true).ok());
    EXPECT_FALSE(move_item(items, 5, false).ok());
    EXPECT_EQ(items, hour_items());
    EXPECT_EQ(remove_item(items, 3), 3U);
    EXPECT_EQ(move_item(items, 4, true).value(), 3U) << "The two minutes of C are free now.";
}

/// Checks a full TV day: an edit at the start keeps each item on a frame and leaves no time open before a soft item.
TEST(RundownEdit, KeepsTheFramesOfADay) {
    ChannelPlan plan;
    plan.channel.id = 1;
    plan.channel.time_zone = "UTC";
    plan.clockwheels = {daytime(1)};
    plan.clockwheels[0].id = 1;
    plan.rules.clockwheel = 1;
    plan.rules.rate = {30000, 1001};
    RundownMaker maker(plan, library());
    auto made = maker.make(monday, monday + day);
    ASSERT_TRUE(made.ok());
    auto items = made.value().items;
    const auto song = std::ranges::find(items, ItemKind::song, &RundownItem::kind);
    const auto index = static_cast<usize>(song - items.begin());
    items.erase(song);
    const auto done = retime(items, index, plan.rules.rate, library(), {monday, monday + day, false});
    ASSERT_TRUE(done.ok()) << done.error().message;
    s64 free_ms = done.value().items.front().starts_ms;
    for (const RundownItem& i : done.value().items) {
        EXPECT_EQ(plan.rules.rate.to_ms(plan.rules.rate.to_tick(i.starts_ms)), i.starts_ms);
        EXPECT_TRUE(i.start == StartMode::hard || i.starts_ms == free_ms) << i.title;
        free_ms = i.ends_ms;
    }
}

}  // namespace
