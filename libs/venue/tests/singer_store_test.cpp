// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/singer_store.hpp>

#include "venue_db_test.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::minute;
using dc::venue::test::open_store;

/// Runs a test on one back end with Maya, Mike and Priya, who have one song each. Two programs have the list open.
class Singers : public dc::venue::test::VenueTest {
protected:
    /// Opens the stores and adds the singers.
    void SetUp() override {
        VenueTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        nights_ = open_store<NightStore>(config_, "vox");
        store_ = open_store<SingerStore>(config_, "vox");
        floor_ = open_store<SingerStore>(config_, "floor");
        ASSERT_TRUE(nights_ && store_ && floor_);
        auto night = nights_->add_night(dc::venue::test::sample_night());
        ASSERT_TRUE(night.ok()) << night.error().message;
        night_ = night.value();
        maya_ = add_singer("Maya");
        mike_ = add_singer("Mike");
        priya_ = add_singer("Priya");
        queen_ = add_song(maya_, "Dancing Queen");
        friends_ = add_song(mike_, "Friends in Low Places");
        valerie_ = add_song(priya_, "Valerie");
    }

    /// Adds a singer and gives the ID.
    SingerId add_singer(const char* name, SingerId before = 0) {
        Singer s;
        s.night = night_;
        s.name = name;
        auto id = store_->add_singer(s, before);
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.value_or(0);
    }

    /// Adds a song of four minutes and gives the ID.
    SongId add_song(SingerId singer, const char* title) {
        SingerSong s;
        s.night = night_;
        s.singer = singer;
        s.title = title;
        s.length_ms = 4 * minute;
        s.queued_ms = at(0);
        auto id = store_->add_song(s);
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.value_or(0);
    }

    /// Reads the list and stops the test when that fails.
    SingerList list() {
        auto l = store_->list(night_);
        EXPECT_TRUE(l.ok()) << (l.ok() ? "" : l.error().message);
        return l.ok() ? std::move(l).value() : SingerList{};
    }

    /// Gives the songs in the order of the turns.
    std::vector<SongId> order() {
        const SingerList l = list();
        std::vector<SongId> ids;
        for (const Turn& turn : TurnRule::of(l.settings.kind).turns(l, at(10))) {
            ids.push_back(turn.song->id);
        }
        return ids;
    }

    /// Gives the names of the singers in the order of the list.
    std::string names() {
        std::string text;
        for (const Singer& s : list().singers) {
            text += s.name + " ";
        }
        return text;
    }

    using Ids = std::vector<SongId>;

    std::unique_ptr<NightStore> nights_;
    std::unique_ptr<SingerStore> store_;
    std::unique_ptr<SingerStore> floor_;
    NightId night_{0};
    SingerId maya_{0};
    SingerId mike_{0};
    SingerId priya_{0};
    SongId queen_{0};
    SongId friends_{0};
    SongId valerie_{0};
};

/// Checks that all the fields come back from the database, and that the other program reads the same list.
TEST_P(Singers, KeepsAllFields) {
    Singer s;
    s.night = night_;
    s.name = "Zoë & Lou";
    s.note = "Likes a low key";
    s.held = true;
    const SingerId zoe = store_->add_singer(s).value();
    SingerSong song;
    song.night = night_;
    song.singer = zoe;
    song.track = 42;
    song.title = "Islands in the Stream";
    song.artist = "Kenny Rogers";
    song.key_shift = -2;
    song.length_ms = 250'000;
    song.queued_ms = at(7);
    const SongId id = store_->add_song(song).value();
    TurnSettings settings;
    settings.kind = TurnKind::between_tracks;
    settings.next = mike_;
    settings.tracks_between = 3;
    settings.track_ms = 200'000;
    settings.change_ms = 5'000;
    settings.stop_ms = at(300);
    ASSERT_TRUE(store_->set_turns(night_, settings).ok());

    const SingerList l = floor_->list(night_).value();
    ASSERT_EQ(l.singers.size(), 4U);
    EXPECT_EQ(l.singers[3].name, s.name);
    EXPECT_EQ(l.singers[3].note, s.note);
    EXPECT_TRUE(l.singers[3].held);
    const SingerSong* read = l.song(id);
    ASSERT_NE(read, nullptr);
    EXPECT_EQ(read->singer, zoe);
    EXPECT_EQ(read->track, 42);
    EXPECT_EQ(read->title, song.title);
    EXPECT_EQ(read->artist, song.artist);
    EXPECT_EQ(read->key_shift, -2);
    EXPECT_EQ(read->length_ms, 250'000);
    EXPECT_EQ(read->queued_ms, at(7));
    EXPECT_EQ(read->state, SongState::waiting);
    EXPECT_EQ(l.settings.kind, TurnKind::between_tracks);
    EXPECT_EQ(l.settings.next, mike_);
    EXPECT_EQ(l.settings.tracks_between, 3);
    EXPECT_EQ(l.settings.track_ms, 200'000);
    EXPECT_EQ(l.settings.change_ms, 5'000);
    EXPECT_EQ(l.settings.stop_ms, at(300));
}

/// Checks the changes of a singer and a song.
TEST_P(Singers, ChangesRows) {
    Singer s = list().singers[0];
    s.name = "Maya R.";
    s.held = true;
    ASSERT_TRUE(store_->update_singer(s).ok());
    SingerSong song = *list().song(friends_);
    song.key_shift = 3;
    ASSERT_TRUE(store_->update_song(song).ok());
    EXPECT_EQ(list().singers[0].name, "Maya R.");
    EXPECT_EQ(list().song(friends_)->key_shift, 3);
    EXPECT_EQ(order(), (Ids{friends_, valerie_}));
    ASSERT_TRUE(store_->remove_song(night_, friends_).ok());
    EXPECT_EQ(order(), Ids{valerie_});
}

/// Checks the refused values.
TEST_P(Singers, RefusesBadValues) {
    Singer s;
    s.night = night_;
    EXPECT_EQ(store_->add_singer(s).error().code, ErrorCode::invalid_argument);
    s.name = "Ann";
    EXPECT_EQ(store_->add_singer(s, 999).error().code, ErrorCode::not_found);
    s.night = night_ + 1;
    EXPECT_EQ(store_->add_singer(s).error().code, ErrorCode::not_found);
    SingerSong song = *list().song(queen_);
    song.key_shift = 13;
    EXPECT_EQ(store_->update_song(song).error().code, ErrorCode::invalid_argument);
    song.key_shift = 0;
    song.singer = 999;
    EXPECT_EQ(store_->add_song(song).error().code, ErrorCode::not_found);
    TurnSettings settings;
    settings.next = 999;
    EXPECT_EQ(store_->set_turns(night_, settings).error().code, ErrorCode::not_found);
    settings.track_ms = 0;
    EXPECT_EQ(store_->set_turns(night_, settings).error().code, ErrorCode::invalid_argument);
}

/// Checks that a move and a new singer change the list, but not whose turn it is.
TEST_P(Singers, MovesSingers) {
    add_singer("Ann", mike_);
    EXPECT_EQ(names(), "Maya Ann Mike Priya ");
    ASSERT_TRUE(store_->move_singer(night_, priya_, maya_).ok());
    EXPECT_EQ(names(), "Priya Maya Ann Mike ");
    EXPECT_EQ(order(), (Ids{queen_, friends_, valerie_}));
    ASSERT_TRUE(store_->move_singer(night_, maya_).ok());
    EXPECT_EQ(names(), "Priya Ann Mike Maya ");
    ASSERT_TRUE(store_->move_singer(night_, maya_, maya_).ok());
    EXPECT_EQ(names(), "Priya Ann Mike Maya ");
    EXPECT_EQ(store_->move_singer(night_, 999).error().code, ErrorCode::not_found);
}

/// Checks that the songs of one singer can change their order.
TEST_P(Singers, MovesSongs) {
    const SongId waterloo = add_song(maya_, "Waterloo");
    EXPECT_EQ(order(), (Ids{queen_, friends_, valerie_, waterloo}));
    ASSERT_TRUE(store_->move_song(night_, waterloo, queen_).ok());
    EXPECT_EQ(order(), (Ids{waterloo, friends_, valerie_, queen_}));
    ASSERT_TRUE(store_->move_song(night_, waterloo).ok());
    EXPECT_EQ(order(), (Ids{queen_, friends_, valerie_, waterloo}));
    EXPECT_EQ(store_->move_song(night_, waterloo, friends_).error().code, ErrorCode::invalid_argument);
}

/// Checks that the turn goes on when the singer whose turn it is goes home.
TEST_P(Singers, RemovesASinger) {
    TurnSettings settings;
    settings.next = mike_;
    ASSERT_TRUE(store_->set_turns(night_, settings).ok());
    ASSERT_TRUE(store_->remove_singer(night_, mike_).ok());
    EXPECT_EQ(list().settings.next, priya_);
    EXPECT_EQ(list().songs.size(), 2U);
    EXPECT_EQ(order(), (Ids{valerie_, queen_}));
    EXPECT_EQ(store_->remove_singer(night_, mike_).error().code, ErrorCode::not_found);
}

/// Checks a song from the start to the end, in two programs.
TEST_P(Singers, SingsASong) {
    ASSERT_TRUE(floor_->start_song(night_, queen_, "floor", at(10)).ok());
    EXPECT_EQ(list().playing()->app, "floor");
    EXPECT_EQ(list().settings.next, mike_);
    EXPECT_EQ(store_->start_song(night_, friends_, "vox", at(10)).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->remove_song(night_, queen_).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->remove_singer(night_, maya_).error().code, ErrorCode::conflict);
    // Vox did not play the song, so it cannot count it.
    EXPECT_EQ(store_->finish_song(night_, queen_, "vox", at(14)).error().code, ErrorCode::conflict);
    ASSERT_TRUE(floor_->finish_song(night_, queen_, "floor", at(14)).ok());
    EXPECT_EQ(floor_->finish_song(night_, queen_, "floor", at(14)).error().code, ErrorCode::conflict);
    const SingerList l = list();
    EXPECT_EQ(l.playing(), nullptr);
    EXPECT_EQ(l.song(queen_)->state, SongState::sung);
    EXPECT_EQ(l.song(queen_)->app, "floor");
    EXPECT_EQ(l.song(queen_)->ended_ms, at(14));
    EXPECT_EQ(l.singer(maya_)->turns_sung, 1);
    EXPECT_EQ(order(), (Ids{friends_, valerie_}));
}

/// Checks that a singer that the host takes first does not take the turn of a different singer.
TEST_P(Singers, ASongOutOfTurnKeepsTheTurn) {
    ASSERT_TRUE(store_->start_song(night_, valerie_, "vox", at(10)).ok());
    EXPECT_EQ(order(), (Ids{queen_, friends_}));
    ASSERT_TRUE(store_->put_back(night_, valerie_).ok());
    EXPECT_EQ(store_->put_back(night_, valerie_).error().code, ErrorCode::conflict);
    EXPECT_EQ(list().song(valerie_)->state, SongState::waiting);
    EXPECT_EQ(list().singer(priya_)->turns_sung, 0);
}

/// Checks that a song that goes back gives the turn back.
TEST_P(Singers, PutBackGivesTheTurnBack) {
    ASSERT_TRUE(store_->start_song(night_, queen_, "vox", at(10)).ok());
    EXPECT_EQ(order(), (Ids{friends_, valerie_}));
    ASSERT_TRUE(floor_->put_back(night_, queen_).ok());
    EXPECT_EQ(order(), (Ids{queen_, friends_, valerie_}));
}

/// Checks the skip with two rules, and that a second skip of the same song does nothing.
TEST_P(Singers, SkipsATurn) {
    ASSERT_TRUE(store_->skip_turn(night_, queen_, at(10)).ok());
    EXPECT_EQ(floor_->skip_turn(night_, queen_, at(10)).error().code, ErrorCode::conflict);
    EXPECT_EQ(order(), (Ids{friends_, valerie_, queen_}));
    TurnSettings settings;
    settings.kind = TurnKind::arrival;
    ASSERT_TRUE(store_->set_turns(night_, settings).ok());
    ASSERT_TRUE(store_->skip_turn(night_, queen_, at(10)).ok());
    EXPECT_EQ(order(), (Ids{friends_, valerie_, queen_}));
}

/// Checks that only one of two programs starts a song or skips a turn, when both do it at the same time.
TEST_P(Singers, OnlyOneProgramWins) {
    for (int round = 0; round < 10; ++round) {
        const auto winners = [&](auto function) { return dc::venue::test::count_winners(*store_, *floor_, function); };
        EXPECT_EQ(winners([&](SingerStore& s) { return s.start_song(night_, queen_, "vox", at(10)).ok(); }), 1);
        ASSERT_TRUE(store_->put_back(night_, queen_).ok());
        EXPECT_EQ(winners([&](SingerStore& s) { return s.skip_turn(night_, queen_, at(10)).ok(); }), 1);
        TurnSettings settings;
        settings.next = maya_;
        ASSERT_TRUE(store_->set_turns(night_, settings).ok());
    }
}

/// Checks that the other program can see the change, and that a night removes its singers.
TEST_P(Singers, RecordsChangesAndGoesWithTheNight) {
    dc::db::ChangeReader reader(dc::db::latest_change_id(floor_->connection()).value());
    ASSERT_TRUE(store_->skip_turn(night_, queen_, at(10)).ok());
    auto batch = reader.poll(floor_->connection());
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    ASSERT_EQ(batch.value().changes.size(), 1U);
    EXPECT_EQ(batch.value().changes[0].entity, "singers");
    EXPECT_EQ(batch.value().changes[0].entity_id, night_);

    ASSERT_TRUE(nights_->remove_night(night_).ok());
    EXPECT_TRUE(list().singers.empty());
    EXPECT_TRUE(list().songs.empty());
    EXPECT_EQ(list().settings.next, 0);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Singers, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
