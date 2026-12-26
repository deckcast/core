// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/mix_player.hpp>

#include "fake_player.hpp"
#include "night_test_util.hpp"
#include "pool_test_util.hpp"

#include <gtest/gtest.h>

#include <set>
#include <vector>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::block;
using dc::venue::test::FakePlayer;
using dc::venue::test::minute;
using dc::venue::test::pool_song;
using dc::venue::test::random_songs;

/// A mix of songs of 10 seconds with a fade of 2 seconds, on two players with one clock.
class MixPlayerTest : public ::testing::Test {
protected:
    /// Moves the clock on in steps of 0.1 seconds, and gives the tracks that started.
    std::vector<s64> run(MixPlayer& mix, s64 ms) {
        std::vector<s64> tracks;
        for (s64 done = 0; done < ms; done += 100) {
            now_ += 100;
            first_.run(100);
            second_.run(100);
            const auto started = mix.update(now_);
            EXPECT_TRUE(started.ok());
            if (started.ok() && started.value()) {
                tracks.push_back(started.value()->track);
            }
        }
        return tracks;
    }

    /// Gives the number of players with a sound.
    [[nodiscard]] int playing() const {
        return int{first_.position().state == PlayerState::playing} +
               int{second_.position().state == PlayerState::playing};
    }

    s64 now_{at(0)};
    PlayLog log_;
    FakePlayer first_{"vox"};
    FakePlayer second_{"vox"};
};

/// Checks that filler plays for two hours with no silence and no song two times.
TEST_F(MixPlayerTest, PlaysTwoHoursWithNoSongTwoTimes) {
    const SongPool pool(random_songs(2000));
    SongSource source(pool, log_, {}, 1);
    MixPlayer mix(source, first_, second_, 2000);
    std::set<s64> seen{mix.start({120.0, {}}, now_).value().track};
    dc::usize count = 1;
    for (int i = 0; i < 7200; ++i) {
        for (const s64 track : run(mix, 1000)) {
            seen.insert(track);
            ++count;
        }
        ASSERT_GE(playing(), 1) << i;
    }
    EXPECT_EQ(seen.size(), count);
    EXPECT_NEAR(static_cast<double>(count), 7200.0 / 8.0, 2.0);
}

/// Checks that the two players overlap for the length of the fade only.
TEST_F(MixPlayerTest, FadesFromOneSongToTheNext) {
    const SongPool pool({pool_song(1), pool_song(2), pool_song(3)});
    SongSource source(pool, log_, {}, 1);
    MixPlayer mix(source, first_, second_, 2000);
    ASSERT_TRUE(mix.start({}, now_).ok());
    EXPECT_EQ(mix.start({}, now_).error().code, ErrorCode::conflict);
    EXPECT_TRUE(run(mix, 7900).empty());
    EXPECT_EQ(run(mix, 100).size(), 1U);
    EXPECT_EQ(playing(), 2);
    EXPECT_TRUE(run(mix, 2000).empty());
    EXPECT_EQ(playing(), 1);
}

/// Checks that a person can skip songs more quickly than the fade.
TEST_F(MixPlayerTest, SkipsAndStops) {
    const SongPool pool({pool_song(1), pool_song(2), pool_song(3), pool_song(4)});
    SongSource source(pool, log_, {}, 1);
    MixPlayer mix(source, first_, second_, 2000);
    EXPECT_EQ(mix.skip(now_).error().code, ErrorCode::conflict);
    std::set<s64> seen{mix.start({}, now_).value().track};
    seen.insert(mix.skip(now_).value().track);
    seen.insert(mix.skip(now_).value().track);
    EXPECT_EQ(seen.size(), 3U);
    mix.stop(0);
    EXPECT_EQ(playing(), 0);
    EXPECT_FALSE(mix.song().has_value());
    EXPECT_TRUE(run(mix, 1000).empty());
    EXPECT_TRUE(mix.start({}, now_).ok());
}

/// Checks that a file that does not open is left out, and that a sound device that does not start is an error.
TEST_F(MixPlayerTest, HandlesFailures) {
    PoolSong broken = pool_song(1);
    broken.title = "broken";
    PoolSong stuck = pool_song(2);
    stuck.title = "stuck";
    const SongPool good({broken, pool_song(3)});
    SongSource source(good, log_, {}, 1);
    MixPlayer mix(source, first_, second_);
    EXPECT_EQ(mix.start({}, now_).value().track, 3);
    mix.stop(0);

    const SongPool bad({broken});
    SongSource no_song(bad, log_, {}, 1);
    EXPECT_EQ(MixPlayer(no_song, first_, second_).start({}, now_).error().code, ErrorCode::not_found);

    const SongPool device({stuck});
    SongSource no_sound(device, log_, {}, 1);
    EXPECT_EQ(MixPlayer(no_sound, first_, second_).start({}, now_).error().code, ErrorCode::io);
    EXPECT_EQ(no_sound.refusal(stuck, now_), SongSource::Refusal::none);
    EXPECT_EQ(playing(), 0);
}

/// Gives a list with one singer and one song in a state.
SingerList one_singer(SongState state, s64 ended_ms = 0) {
    SingerList list;
    Singer singer;
    singer.id = 1;
    list.singers.push_back(singer);
    SingerSong song;
    song.id = 1;
    song.singer = 1;
    song.state = state;
    song.ended_ms = ended_ms;
    list.songs.push_back(song);
    return list;
}

/// Checks the filler before, during and after a singer.
TEST(FillerState, FollowsTheSingers) {
    const FillerSettings settings;
    const FillerState before = filler_state(one_singer(SongState::waiting), settings, at(0), at(0));
    EXPECT_TRUE(before.play);
    EXPECT_FALSE(before.nobody);
    EXPECT_FALSE(filler_state(one_singer(SongState::playing), settings, at(0), at(30)).play);

    const SingerList sung = one_singer(SongState::sung, at(10));
    EXPECT_FALSE(filler_state(sung, settings, at(0), at(10) + 1999).play);
    const FillerState after = filler_state(sung, settings, at(0), at(10) + 2000);
    EXPECT_TRUE(after.play);
    EXPECT_TRUE(after.nobody);
    EXPECT_FALSE(after.tell_host);
    EXPECT_TRUE(filler_state(sung, settings, at(0), at(15)).tell_host);
}

/// Checks the settings that turn off the filler and the message to the host.
TEST(FillerState, ObeysTheSettings) {
    FillerSettings settings;
    settings.between_singers = false;
    EXPECT_FALSE(filler_state(one_singer(SongState::waiting), settings, at(0), at(1)).play);
    EXPECT_TRUE(filler_state({}, settings, at(0), at(1)).play);
    settings.when_nobody_waits = false;
    settings.tell_host_after_ms = 0;
    const FillerState off = filler_state({}, settings, at(0), at(60));
    EXPECT_FALSE(off.play);
    EXPECT_FALSE(off.tell_host);

    dc::SettingsMap map;
    settings.bind(map, "filler");
    EXPECT_EQ(map.keys().size(), 4U);
}

/// Checks that guest mode follows the jukebox blocks of the plan.
TEST(GuestsSelect, FollowsThePlan) {
    NightPlan plan;
    plan.night = dc::venue::test::sample_night();
    plan.blocks = {block(1, "floor", 0, 60, BlockKind::jukebox), block(2, "floor", 60, 120, BlockKind::dj_set),
                   block(3, "", 120, 180, BlockKind::jukebox)};
    EXPECT_TRUE(guests_select(plan, "floor", at(30)));
    EXPECT_FALSE(guests_select(plan, "vox", at(30)));
    EXPECT_FALSE(guests_select(plan, "floor", at(60)));
    EXPECT_TRUE(guests_select(plan, "vox", at(130)));
    EXPECT_FALSE(guests_select(plan, "floor", at(0) - minute));
}

}  // namespace
