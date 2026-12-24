// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/rotation.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace dc::broadcast;
using dc::s64;
using dc::usize;

constexpr s64 minute = 60'000;

/// Makes a library item.
RotationItem song(MediaId id, const char* artist, const char* title, const char* category) {
    return {id, artist, title, "", category};
}

/// An empty library gives nothing.
TEST(Rotation, EmptyLibraryGivesNothing) {
    Rotation r;
    EXPECT_FALSE(r.pick(0).has_value());
    EXPECT_FALSE(r.pick_from("A", 0).has_value());
}

/// The rules ignore the case, and end at their time.
TEST(Rotation, ArtistSeparationIgnoresCase) {
    Rotation r;
    r.record(song(1, "The Band", "One", "A"), 0);
    EXPECT_FALSE(r.allowed(song(2, "the band", "Two", "A"), 10 * minute));
    EXPECT_TRUE(r.allowed(song(2, "the band", "Two", "A"), 45 * minute));
    EXPECT_TRUE(r.allowed(song(3, "Other", "Three", "A"), minute));
}

/// Each rule blocks alone, and 0 turns it off.
TEST(Rotation, EachRule) {
    const RotationItem played{1, "Artist", "Title", "Album", "A"};
    const RotationItem same_album{2, "X", "Y", "ALBUM", "A"};
    const RotationItem same_title{3, "X", "TITLE", "Z", "A"};
    Rotation r;
    r.set_rules({0, 0, 10, 0});
    r.record(played, 0);
    EXPECT_FALSE(r.allowed(same_album, 9));
    EXPECT_TRUE(r.allowed(same_title, 9));
    r.set_rules({0, 10, 0, 0});
    EXPECT_FALSE(r.allowed(same_title, 9));
    EXPECT_TRUE(r.allowed(same_album, 9));
    r.set_rules({0, 0, 0, 10});
    EXPECT_FALSE(r.allowed(played, 9));
    EXPECT_TRUE(r.allowed(played, 10));
}

/// A pick never takes a blocked item when an allowed one is there.
TEST(Rotation, PickObeysRules) {
    Rotation r;
    const std::vector<RotationItem> lib{song(1, "X", "a", "A"), song(2, "X", "b", "A"), song(3, "Y", "c", "A")};
    r.set_library(lib);
    r.record(lib[0], 0);
    for (int i = 0; i < 20; ++i) {
        const auto p = r.pick(minute);
        ASSERT_TRUE(p.has_value());
        EXPECT_EQ(p->index, 2U);
        EXPECT_FALSE(p->relaxed);
    }
}

/// When all is blocked, the oldest play comes back.
TEST(Rotation, RelaxesWhenNothingIsAllowed) {
    Rotation r;
    const std::vector<RotationItem> lib{song(1, "X", "a", "A"), song(2, "X", "b", "A")};
    r.set_library(lib);
    r.record(lib[1], 0);
    r.record(lib[0], minute);
    for (const auto& p : {r.pick(2 * minute), r.pick_from("A", 2 * minute)}) {
        ASSERT_TRUE(p.has_value());
        EXPECT_TRUE(p->relaxed);
        EXPECT_EQ(p->index, 1U);
    }
}

/// The weights set the shares, also when one category is blocked.
TEST(Rotation, WeightsSetTheShare) {
    Rotation r(42);
    r.set_rules(SeparationRules{0, 0, 0, 0});
    r.set_weights({{"Power", 3}, {"Gold", 1}, {"Off", 0}});
    const std::vector<RotationItem> lib{song(1, "A", "a", "Power"), song(2, "B", "b", "Gold"),
                                        song(3, "C", "c", "Off")};
    r.set_library(lib);
    std::map<usize, int> counts;
    for (int i = 0; i < 4000; ++i) {
        counts[r.pick(i)->index]++;
    }
    EXPECT_EQ(counts[2], 0);
    EXPECT_NEAR(counts[0] / 4000.0, 0.75, 0.04);
    EXPECT_NEAR(counts[1] / 4000.0, 0.25, 0.04);
    r.set_rules(SeparationRules{0, 0, 0, minute});
    r.record(lib[0], 5000);
    EXPECT_EQ(r.pick(5001)->index, 1U);
}

/// The plays stay when the library changes. An item that is new comes first.
TEST(Rotation, LeastRecentlyPlayedFirst) {
    Rotation r;
    r.set_rules(SeparationRules{0, 0, 0, 0});
    std::vector<RotationItem> lib{song(1, "A", "a", "P"), song(2, "B", "b", "P"), song(3, "C", "c", "P")};
    r.record(lib[0], 0);
    r.record(lib[2], 1);
    r.set_library(lib);
    r.record(lib[1], 2);
    EXPECT_EQ(r.pick(3)->index, 0U);
    r.record(lib[0], 3);
    EXPECT_EQ(r.pick(4)->index, 2U);
    lib.push_back(song(4, "D", "d", "P"));
    r.set_library(lib);
    EXPECT_EQ(r.pick(5)->index, 3U);
}

/// Compares long runs with a search of all the items, for two orders of the library.
TEST(Rotation, SameAsFullSearch) {
    std::vector<std::string> texts;
    for (int i = 0; i < 300; ++i) {
        texts.push_back("Artist " + std::to_string(i * i % 37));
        texts.push_back("Title " + std::to_string(i % 211));
    }
    std::vector<RotationItem> lib;
    for (int i = 0; i < 300; ++i) {
        lib.push_back({i + 1, texts[static_cast<usize>(2 * i)], texts[static_cast<usize>(2 * i + 1)], "",
                       i % 5 == 0 ? "A" : "B"});
    }
    std::vector<RotationItem> turned(lib.rbegin(), lib.rend());
    Rotation first;
    Rotation second;
    first.set_library(lib);
    second.set_library(turned);
    std::map<MediaId, s64> plays;
    int relaxed = 0;
    for (int n = 0; n < 3000; ++n) {
        const s64 now = n * 3 * minute;
        const auto a = first.pick(now);
        const auto b = second.pick(now);
        ASSERT_TRUE(a && b);
        const RotationItem& item = lib[a->index];
        ASSERT_EQ(item.id, turned[b->index].id);
        const auto last = [&plays](const RotationItem& i) {
            const auto at = plays.find(i.id);
            return at == plays.end() ? s64{-1} : at->second;
        };
        const bool any = std::any_of(lib.begin(), lib.end(), [&](const auto& i) { return first.allowed(i, now); });
        ASSERT_EQ(a->relaxed, !any);
        relaxed += a->relaxed ? 1 : 0;
        for (const RotationItem& other : lib) {
            if (other.category == item.category && (a->relaxed || first.allowed(other, now))) {
                ASSERT_LE(last(item), last(other));
            }
        }
        first.record(item, now);
        second.record(item, now);
        plays[item.id] = now;
    }
    EXPECT_LT(relaxed, 3000);
}

}  // namespace
