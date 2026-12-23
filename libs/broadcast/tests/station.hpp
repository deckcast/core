// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A station for the tests: a channel with shows, clockwheels and a library.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/plan_store.hpp>
#include <deckcast/broadcast/rundown.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::broadcast::test {

inline constexpr s64 minute = 60'000;
inline constexpr s64 hour = 60 * minute;
inline constexpr s64 day = 24 * hour;
inline constexpr s64 monday = 1'804'982'400'000 + day;  ///< 2027-03-15 00:00 UTC.

/// Makes a library of songs in two categories, jingles, adverts and one news item with the key 9000.
inline std::vector<MediaItem> library(int songs = 400) {
    std::vector<MediaItem> out;
    for (int i = 0; i < songs; ++i) {
        const std::string n = std::to_string(i);
        out.push_back({i + 1, ItemKind::song, "Song " + n, "Artist " + std::to_string(i % (songs / 4 + 1)),
                       "Album " + n, i % 3 == 0 ? "Power" : "Gold", 150'000 + i * 7919 % 120'000});
    }
    for (int i = 0; i < 6; ++i) {
        out.push_back({5000 + i, ItemKind::jingle, "Jingle " + std::to_string(i), "", "", "Jingles", 8'000 + i * 500});
        out.push_back({6000 + i, ItemKind::advert, "Advert " + std::to_string(i), "", "", "Adverts", 30'000});
    }
    out.push_back({9000, ItemKind::program, "News", "", "", "", 3 * minute});
    return out;
}

/// Makes a slot that picks from a category.
inline ClockSlot pick(const char* category) {
    ClockSlot slot;
    slot.category = category;
    return slot;
}

/// Makes an hour with news at the full hour, songs, jingles and an advert break at half past.
inline Clockwheel daytime(ChannelId channel) {
    Clockwheel wheel{0, channel, "Daytime", {}};
    ClockSlot news;
    news.kind = SlotKind::item;
    news.start = StartMode::hard;
    news.media = 9000;
    news.length_ms = 3 * minute;
    wheel.slots.push_back(news);
    for (int half = 0; half < 2; ++half) {
        for (int i = 0; i < 7; ++i) {
            wheel.slots.push_back(pick(i % 3 == 0 ? "Power" : "Gold"));
        }
        ClockSlot adverts = pick("Adverts");
        adverts.kind = SlotKind::fill;
        adverts.length_ms = 2 * minute;
        if (half == 0) {
            adverts.start = StartMode::hard;
            adverts.offset_ms = 30 * minute;
        }
        wheel.slots.push_back(adverts);
        wheel.slots.push_back(pick("Jingles"));
        wheel.slots.back().length_ms = 10'000;
    }
    return wheel;
}

/// Gives the key of a save, or 0 after an error.
inline s64 key(const Result<s64>& saved) {
    EXPECT_TRUE(saved.ok()) << (saved.ok() ? "" : saved.error().message);
    return saved.value_or(0);
}

/// Saves a channel with a breakfast show on each work day and the daytime clockwheel. Gives the channel.
inline ChannelId save_station(PlanStore& store, const char* zone = "UTC") {
    const ChannelId channel = key(store.save(Channel{0, ChannelKind::radio, "FM", zone}));
    const ClockwheelId wheel = key(store.save(daytime(channel)));
    Clockwheel music{0, channel, "Music", {pick("Power"), pick("Gold")}};
    const ClockwheelId breakfast = key(store.save(music));
    ChannelRules rules;
    rules.channel = channel;
    rules.clockwheel = wheel;
    rules.weights = {{"Power", 3}, {"Gold", 1}};
    key(store.save(rules));
    const ShowId show = key(store.save(Show{0, channel, "Breakfast", "Sam", "", 0, breakfast}));
    key(store.save(
        ShowTime{0, show, monday / 1000 + 7 * 3600 + 1800, 2 * 3600, "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", 0}));
    return channel;
}

/// Checks the rules that each rundown obeys: the items are in order, have a length and leave no time open.
inline void expect_continuous(const Rundown& rundown) {
    s64 free_ms = rundown.from_ms;
    for (const RundownItem& item : rundown.items) {
        ASSERT_LT(item.starts_ms, item.ends_ms) << item.title;
        if (item.secondary()) {
            ASSERT_LE(item.ends_ms, free_ms) << item.title;
            continue;
        }
        ASSERT_EQ(item.starts_ms, free_ms) << item.title;
        free_ms = item.ends_ms;
    }
    EXPECT_GE(free_ms, rundown.to_ms);
}

}  // namespace dc::broadcast::test
