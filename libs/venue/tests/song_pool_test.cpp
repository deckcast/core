// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/song_pool.hpp>

#include "pool_test_util.hpp"

#include <gtest/gtest.h>

#include <set>
#include <vector>

namespace {

using namespace dc::venue;
using dc::f64;
using dc::s64;
using dc::usize;
using dc::venue::test::pool_song;
using dc::venue::test::random_songs;

/// Checks the neighbors on the wheel, also around its end.
TEST(WheelKey, MixesWithItsNeighbors) {
    const WheelKey key{12, true};
    EXPECT_TRUE(key.mixes_with({12, true}));
    EXPECT_TRUE(key.mixes_with({1, true}));
    EXPECT_TRUE(key.mixes_with({11, true}));
    EXPECT_TRUE(key.mixes_with({12, false}));
    EXPECT_FALSE(key.mixes_with({1, false}));
    EXPECT_FALSE(key.mixes_with({2, true}));
    EXPECT_FALSE(key.mixes_with({}));
    EXPECT_FALSE(WheelKey{}.mixes_with({}));
}

/// Checks that half and double tempo are the same tempo.
TEST(SongPool, TempoDistanceIgnoresOctaves) {
    EXPECT_NEAR(SongPool::tempo_distance(70, 140), 0.0, 1e-12);
    EXPECT_NEAR(SongPool::tempo_distance(127, 129), SongPool::tempo_distance(129, 254), 1e-9);
    EXPECT_DOUBLE_EQ(SongPool::tempo_distance(0, 120), 0.5);
}

/// Checks that songs that cannot be found again are left out.
TEST(SongPool, LeavesOutSongsWithNoTrackAndDoubles) {
    const SongPool pool({pool_song(0, 100), pool_song(1, 100), pool_song(1, 120), pool_song(2)});
    EXPECT_EQ(pool.songs().size(), 2U);
    ASSERT_NE(pool.find(1), nullptr);
    EXPECT_EQ(pool.find(0), nullptr);
    EXPECT_EQ(pool.find(3), nullptr);
}

/// Checks the order of the visits against the distances of all the songs, for tempos in the full range.
TEST(SongPool, VisitsTheNearestTempoFirst) {
    auto songs = random_songs(500);
    songs.push_back(pool_song(1000));
    const SongPool pool(songs);
    for (const f64 bpm : {60.0, 64.0, 90.5, 127.9, 128.0, 128.1, 179.0, 256.0}) {
        std::set<s64> seen;
        f64 last = 0.0;
        pool.visit_near(bpm, [&](const PoolSong& song) {
            const f64 distance = SongPool::tempo_distance(song.bpm, bpm);
            EXPECT_GE(distance, last - 1e-12) << bpm;
            last = distance;
            seen.insert(song.track);
            return true;
        });
        EXPECT_EQ(seen.size(), 501U);
    }
}

/// Checks that a visit stops when the function gives false, and that it goes around the end.
TEST(SongPool, AVisitStops) {
    const SongPool pool({pool_song(1, 100), pool_song(2, 110), pool_song(3)});
    int calls = 0;
    const auto stop = [&](const PoolSong&) {
        ++calls;
        return false;
    };
    pool.visit_near(100, stop);
    pool.visit_from(2, stop);
    EXPECT_EQ(calls, 2);
    std::vector<s64> tracks;
    pool.visit_from(2, [&](const PoolSong& song) {
        tracks.push_back(song.track);
        return true;
    });
    ASSERT_EQ(tracks.size(), 3U);
    EXPECT_EQ(tracks.front(), 3);
    SongPool().visit_near(100, stop);
    SongPool().visit_from(0, stop);
    EXPECT_EQ(calls, 2);
}

}  // namespace
