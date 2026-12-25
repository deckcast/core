// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/song_source.hpp>

#include "night_test_util.hpp"
#include "pool_test_util.hpp"

#include <deckcast/base/settings.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

namespace {

using namespace dc::venue;
using dc::f64;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::minute;
using dc::venue::test::pool_song;
using dc::venue::test::random_songs;

/// Checks that the next song has a near tempo and a key that mixes, when the pool has one.
TEST(SongSource, SelectsTheTempoAndTheKey) {
    const SongPool pool(random_songs(10'000));
    PlayLog log;
    SongSource source(pool, log, {}, 1);
    const MixTarget target{124.0, {8, true}};
    int same_key = 0;
    for (int i = 0; i < 100; ++i) {
        const auto song = source.next(target, at(i));
        ASSERT_TRUE(song.has_value());
        source.started(*song, at(i));
        EXPECT_LT(SongPool::tempo_distance(song->bpm, target.bpm), 0.061);
        same_key += song->key.mixes_with(target.key) ? 1 : 0;
    }
    EXPECT_EQ(same_key, 100);
    // With no good key near the tempo, the tempo decides.
    const SongPool other({pool_song(1, 124.0), pool_song(2, 90.0)});
    SongSource small(other, log, {}, 1);
    small.started(*other.find(1), at(0));
    EXPECT_EQ(small.next(target, at(1))->track, 2);
}

/// Checks that two nights with different random numbers are not the same.
TEST(SongSource, IsNotTheSameEachNight) {
    const SongPool pool(random_songs(1000));
    PlayLog log;
    std::vector<s64> first;
    std::vector<s64> second;
    SongSource a(pool, log, {}, 1);
    SongSource b(pool, log, {}, 2);
    for (int i = 0; i < 10; ++i) {
        first.push_back(a.next({}, at(0))->track);
        second.push_back(b.next({}, at(0))->track);
    }
    EXPECT_NE(first, second);
}

/// Checks each reason to refuse a song.
TEST(SongSource, RefusesSongs) {
    const SongPool pool({pool_song(1), pool_song(2), pool_song(3)});
    PlayLog log;
    SongLimits limits;
    limits.no_repeat_ms = 120 * minute;
    limits.longest_ms = 300'000;
    SongSource source(pool, log, limits, 1);
    using Refusal = SongSource::Refusal;

    source.started(*pool.find(1), at(0));
    EXPECT_EQ(source.refusal(*pool.find(1), at(119)), Refusal::played_recently);
    EXPECT_EQ(source.refusal(*pool.find(1), at(120)), Refusal::none);

    source.set_blocked(std::vector<s64>{2});
    source.failed(*pool.find(3));
    EXPECT_EQ(source.refusal(*pool.find(2), at(0)), Refusal::blocked);
    source.set_blocked({});
    EXPECT_EQ(source.refusal(*pool.find(2), at(0)), Refusal::none);
    EXPECT_EQ(source.refusal(*pool.find(3), at(0)), Refusal::blocked);

    PoolSong longer = pool_song(4);
    longer.length_ms = 300'001;
    EXPECT_EQ(source.refusal(longer, at(0)), Refusal::too_long);
}

/// Checks that an artist does not play two times in sequence, but only when there is a different one.
TEST(SongSource, KeepsAnArtistApart) {
    const SongPool pool({pool_song(1, 0, "ABBA"), pool_song(2, 0, "abba"), pool_song(3, 0, "Queen")});
    PlayLog log;
    SongSource source(pool, log, {}, 1);
    source.started(*pool.find(1), at(0));
    EXPECT_EQ(source.next({}, at(1))->track, 3);
    source.set_blocked(std::vector<s64>{3});
    EXPECT_EQ(source.next({}, at(1))->track, 2);
}

/// Checks that a small pool plays the oldest song again, but not a blocked one, and that an empty pool gives nothing.
TEST(SongSource, ASmallPoolIsNotSilent) {
    const SongPool pool({pool_song(1), pool_song(2), pool_song(3)});
    PlayLog log;
    SongSource source(pool, log, {}, 1);
    for (const s64 track : {2, 1, 3}) {
        source.started(*pool.find(track), at(10 - track));
    }
    EXPECT_EQ(source.next({}, at(20))->track, 3);
    source.set_blocked(std::vector<s64>{3});
    EXPECT_EQ(source.next({}, at(20))->track, 2);
    source.set_blocked(std::vector<s64>{1, 2, 3});
    EXPECT_FALSE(source.next({}, at(20)).has_value());

    const SongPool nothing;
    SongSource empty(nothing, log, {}, 1);
    EXPECT_FALSE(empty.next({120.0, {}}, at(0)).has_value());
}

/// The fixture of the guest list, with ten songs of one artist each.
class GuestSourceTest : public ::testing::Test {
protected:
    /// Gives ten songs.
    static std::vector<PoolSong> ten_songs() {
        std::vector<PoolSong> songs;
        for (s64 i = 1; i <= 10; ++i) {
            songs.push_back(pool_song(i, 0, "Artist " + std::to_string(i)));
        }
        return songs;
    }

    SongPool pool_{ten_songs()};
    PlayLog log_;
    GuestSource source_{pool_, log_, {}, {}, 1};
};

/// Checks the limit of songs for one guest, which ends for each song on its own.
TEST_F(GuestSourceTest, LimitsEachGuest) {
    EXPECT_EQ(source_.pick("ana", 1, at(0)), PickAnswer::accepted);
    EXPECT_EQ(source_.pick("ana", 2, at(10)), PickAnswer::accepted);
    EXPECT_EQ(source_.pick("ana", 3, at(10)), PickAnswer::accepted);
    EXPECT_EQ(source_.pick("ana", 4, at(29)), PickAnswer::too_many);
    EXPECT_EQ(source_.pick("ben", 4, at(29)), PickAnswer::accepted);
    EXPECT_EQ(source_.picks_left("ana", at(30)), 1);
    EXPECT_EQ(source_.pick("ana", 5, at(30)), PickAnswer::accepted);

    EXPECT_TRUE(source_.remove(5));
    EXPECT_FALSE(source_.remove(5));
    EXPECT_EQ(source_.picks_left("ana", at(30)), 0);
}

/// Checks the answers for a song that cannot be in the list.
TEST_F(GuestSourceTest, AnswersTheGuest) {
    EXPECT_EQ(source_.pick("ana", 99, at(0)), PickAnswer::not_in_pool);
    EXPECT_EQ(source_.pick("ana", 1, at(0)), PickAnswer::accepted);
    EXPECT_EQ(source_.pick("ben", 1, at(0)), PickAnswer::in_list);
    source_.started(*pool_.find(1), at(1));
    EXPECT_TRUE(source_.waiting().empty());
    EXPECT_EQ(source_.pick("ben", 1, at(2)), PickAnswer::played_recently);
    source_.set_blocked(std::vector<s64>{2});
    EXPECT_EQ(source_.pick("ben", 2, at(2)), PickAnswer::not_now);
    SongLimits limits;
    limits.longest_ms = 1000;
    source_.set_limits(limits);
    EXPECT_EQ(source_.pick("ben", 3, at(2)), PickAnswer::too_long);
    EXPECT_EQ(source_.picks_left("ben", at(2)), 3);
}

/// Checks that the songs of the guests play in order before the songs of the pool.
TEST_F(GuestSourceTest, PlaysTheGuestsFirst) {
    ASSERT_EQ(source_.pick("ana", 7, at(0)), PickAnswer::accepted);
    ASSERT_EQ(source_.pick("ben", 4, at(0)), PickAnswer::accepted);
    ASSERT_EQ(source_.pick("ana", 9, at(0)), PickAnswer::accepted);
    source_.set_blocked(std::vector<s64>{4});
    for (const s64 track : {7, 9}) {
        const auto song = source_.next({}, at(1));
        ASSERT_EQ(song->track, track);
        source_.started(*song, at(1));
    }
    const auto from_pool = source_.next({}, at(1));
    ASSERT_TRUE(from_pool.has_value());
    EXPECT_NE(from_pool->track, 4);
    source_.set_blocked({});
    EXPECT_EQ(source_.next({}, at(1))->track, 4);
}

/// Checks that a song of the last artist waits for the next song, and that the list can stop with no pool.
TEST(GuestSource, KeepsAnArtistApart) {
    const SongPool pool({pool_song(1, 0, "ABBA"), pool_song(2, 0, "ABBA"), pool_song(3, 0, "Queen")});
    PlayLog log;
    GuestLimits guest;
    guest.fill = false;
    GuestSource source(pool, log, {}, guest, 1);
    EXPECT_FALSE(source.next({}, at(0)).has_value());
    for (const s64 track : {1, 2, 3}) {
        ASSERT_EQ(source.pick("ana", track, at(0)), PickAnswer::accepted);
    }
    for (const s64 track : {1, 3, 2}) {
        const auto song = source.next({}, at(0));
        ASSERT_EQ(song->track, track);
        source.started(*song, at(0));
    }
    EXPECT_FALSE(source.next({}, at(0)).has_value());
}

/// Checks that the limits keep their values in the settings, and that a wrong value gives the default.
TEST(SongLimits, KeepTheirValues) {
    SongLimits limits;
    GuestLimits guest;
    dc::SettingsMap map;
    limits.bind(map, "guest_mode");
    guest.bind(map, "guest_mode");
    limits.longest_ms = 420'000;
    limits.artist_apart = false;
    guest.songs = 5;
    dc::Settings settings;
    map.save(settings);
    map.reset();
    EXPECT_EQ(guest.songs, 3);
    map.load(settings);
    EXPECT_EQ(limits.longest_ms, 420'000);
    EXPECT_FALSE(limits.artist_apart);
    EXPECT_EQ(guest.songs, 5);
    settings.set("guest_mode.songs", 0);
    map.load(settings);
    EXPECT_EQ(guest.songs, 3);
}

}  // namespace
