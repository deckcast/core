// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/singer_player.hpp>

#include "fake_player.hpp"
#include "venue_db_test.hpp"

#include <gtest/gtest.h>

#include <memory>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::venue::test::at;
using dc::venue::test::FakePlayer;
using dc::venue::test::open_store;

/// Runs Floor and Vox on one database file, each with its own store and player.
class TwoPrograms : public ::testing::Test {
protected:
    /// Adds a night with one singer.
    void SetUp() override {
        night_ = open_store<NightStore>(file_.config(), "vox")->add_night(dc::venue::test::sample_night()).value();
        Singer s;
        s.night = night_;
        s.name = "Maya";
        singer_ = vox_store_->add_singer(s).value();
    }

    /// Adds a song and gives the ID.
    SongId add_song(const char* title) {
        SingerSong s;
        s.night = night_;
        s.singer = singer_;
        s.title = title;
        return vox_store_->add_song(s).value();
    }

    /// Gives the state of a song in the list.
    SongState state(SongId id) { return vox_store_->list(night_).value().song(id)->state; }

    dc::db::test::TempDatabase file_{"venue_singer_player"};
    std::unique_ptr<SingerStore> vox_store_ = open_store<SingerStore>(file_.config(), "vox");
    std::unique_ptr<SingerStore> floor_store_ = open_store<SingerStore>(file_.config(), "floor");
    FakePlayer vox_player_{"vox"};
    FakePlayer floor_player_{"floor"};
    SingerPlayer vox_{*vox_store_, vox_player_};
    SingerPlayer floor_{*floor_store_, floor_player_};
    NightId night_{0};
    SingerId singer_{0};
};

/// Checks that a song counts one time, and only in the program that played it.
TEST_F(TwoPrograms, ASongCountsInOneProgram) {
    const SongId song = add_song("Song");
    ASSERT_TRUE(floor_.start(night_, song, at(10)).ok());
    EXPECT_EQ(floor_player_.position().state, PlayerState::playing);
    EXPECT_EQ(vox_.start(night_, song, at(10)).error().code, ErrorCode::conflict);
    EXPECT_EQ(vox_player_.position().state, PlayerState::empty);
    EXPECT_FALSE(floor_.update(at(11)).value().has_value());
    floor_player_.run(20'000);

    EXPECT_FALSE(vox_.update(at(12)).value().has_value());
    const auto finished = floor_.update(at(12)).value();
    ASSERT_TRUE(finished.has_value());
    EXPECT_EQ(finished->id, song);
    EXPECT_EQ(finished->app, "floor");
    EXPECT_EQ(finished->started_ms, at(10));
    EXPECT_EQ(finished->ended_ms, at(12));
    EXPECT_FALSE(floor_.update(at(13)).value().has_value());
    EXPECT_EQ(state(song), SongState::sung);
    EXPECT_EQ(vox_store_->list(night_).value().singers[0].turns_sung, 1);
}

/// Checks that a file that does not open, and a player that does not start, leave the song in the list.
TEST_F(TwoPrograms, AFailureKeepsTheSong) {
    for (const char* title : {"broken", "stuck"}) {
        const SongId song = add_song(title);
        EXPECT_EQ(vox_.start(night_, song, at(10)).error().code, ErrorCode::io) << title;
        EXPECT_EQ(state(song), SongState::waiting) << title;
        EXPECT_EQ(vox_player_.position().state, PlayerState::empty) << title;
        EXPECT_FALSE(vox_.song().has_value()) << title;
    }
    EXPECT_EQ(vox_.start(night_, 999, at(10)).error().code, ErrorCode::not_found);
}

/// Checks the stop of the host, with the song finished and with the song back in the list.
TEST_F(TwoPrograms, TheHostStopsASong) {
    const SongId song = add_song("Song");
    EXPECT_EQ(vox_.put_back().error().code, ErrorCode::conflict);
    EXPECT_EQ(vox_.finish(0, at(10)).error().code, ErrorCode::conflict);
    ASSERT_TRUE(vox_.start(night_, song, at(10)).ok());
    EXPECT_EQ(vox_.start(night_, song, at(10)).error().code, ErrorCode::conflict);
    ASSERT_TRUE(vox_.put_back().ok());
    EXPECT_EQ(state(song), SongState::waiting);
    ASSERT_TRUE(vox_.start(night_, song, at(11)).ok());
    EXPECT_EQ(vox_.finish(500, at(12)).value().ended_ms, at(12));
    EXPECT_EQ(state(song), SongState::sung);
}

/// Checks that a program does not count a song that the other program put back.
TEST_F(TwoPrograms, ASongThatWentBackDoesNotCount) {
    const SongId song = add_song("Song");
    ASSERT_TRUE(floor_.start(night_, song, at(10)).ok());
    ASSERT_TRUE(vox_store_->put_back(night_, song).ok());
    floor_player_.run(20'000);
    EXPECT_EQ(floor_.update(at(12)).error().code, ErrorCode::conflict);
    EXPECT_FALSE(floor_.song().has_value());
    EXPECT_EQ(vox_store_->list(night_).value().singers[0].turns_sung, 0);
}

}  // namespace
