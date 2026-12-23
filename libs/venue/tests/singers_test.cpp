// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/singers.hpp>

#include "night_test_util.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

namespace {

using namespace dc::venue;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::minute;

/// Adds a singer with the next ID.
SingerId add_singer(SingerList& list, bool held = false) {
    Singer s;
    s.id = static_cast<s64>(list.singers.size()) + 1;
    s.held = held;
    list.singers.push_back(s);
    return s.id;
}

/// Adds a song of four minutes. The ID is 10 times the singer plus the number of the song, for example 21.
SongId add_song(SingerList& list, SingerId singer, s64 number, s64 queued_minutes = 0) {
    SingerSong s;
    s.id = singer * 10 + number;
    s.singer = singer;
    s.length_ms = 4 * minute;
    s.queued_ms = at(queued_minutes);
    list.songs.push_back(s);
    return s.id;
}

/// Gives three singers: the first one has two songs, the second one has one, and the third one has two.
SingerList three_singers(TurnKind kind = TurnKind::rotation) {
    SingerList list;
    list.settings.kind = kind;
    list.settings.change_ms = minute;
    for (int i = 0; i < 3; ++i) {
        add_singer(list);
    }
    add_song(list, 1, 1, 0);
    add_song(list, 1, 2, 1);
    add_song(list, 2, 1, 5);
    add_song(list, 3, 1, 3);
    add_song(list, 3, 2, 4);
    return list;
}

/// Gives the IDs of the songs in the order of the turns.
std::vector<SongId> order(const SingerList& list, s64 now_ms = at(0)) {
    std::vector<SongId> ids;
    for (const Turn& turn : TurnRule::of(list.settings.kind).turns(list, now_ms)) {
        EXPECT_EQ(turn.singer->id, turn.song->singer);
        ids.push_back(turn.song->id);
    }
    return ids;
}

/// Checks that each singer sings one song in each round.
TEST(TurnRules, RotationGivesEachSingerOneSong) {
    SingerList list = three_singers();
    EXPECT_EQ(order(list), (std::vector<SongId>{11, 21, 31, 12, 32}));
    list.settings.next = 2;
    EXPECT_EQ(order(list), (std::vector<SongId>{21, 31, 11, 32, 12}));
    list.settings.next = 99;  // The singer is not in the list any more.
    EXPECT_EQ(order(list), (std::vector<SongId>{11, 21, 31, 12, 32}));
}

/// Checks that the songs of a singer who is held, and songs that are not waiting, get no turn.
TEST(TurnRules, HeldSingersGetNoTurn) {
    SingerList list = three_singers();
    list.singers[0].held = true;
    EXPECT_EQ(order(list), (std::vector<SongId>{21, 31, 32}));
    list.songs[3].state = SongState::sung;
    EXPECT_EQ(order(list), (std::vector<SongId>{21, 32}));
}

/// Checks the order of arrival, which ignores the next singer.
TEST(TurnRules, ArrivalUsesTheTimeOfTheRequest) {
    SingerList list = three_singers(TurnKind::arrival);
    list.settings.next = 2;
    EXPECT_EQ(order(list), (std::vector<SongId>{11, 12, 31, 32, 21}));
}

/// Checks the times: the song that plays, the change between singers, and a song with no length.
TEST(TurnRules, CalculatesTheTimes) {
    SingerList list = three_singers();
    list.songs[0].state = SongState::playing;
    list.songs[0].started_ms = at(10);
    list.songs[2].length_ms = 0;
    list.settings.track_ms = 3 * minute;
    list.settings.stop_ms = at(23);
    const auto turns = TurnRule::of(list.settings.kind).turns(list, at(12));
    ASSERT_EQ(turns.size(), 4U);
    EXPECT_EQ(turns[0].song->id, 12);
    EXPECT_EQ(turns[0].starts_ms, at(15));
    EXPECT_EQ(turns[1].starts_ms, at(20));
    EXPECT_EQ(turns[2].starts_ms, at(24));
    EXPECT_TRUE(turns[1].in_time);
    EXPECT_FALSE(turns[2].in_time);
    // A song that plays too long moves the next turn.
    EXPECT_EQ(TurnRule::of(list.settings.kind).turns(list, at(18))[0].starts_ms, at(19));
}

/// Checks that the DJ tracks come after the last singer, and that a turn is not in the past.
TEST(TurnRules, TracksComeBetweenTheSingers) {
    SingerList list = three_singers(TurnKind::between_tracks);
    list.settings.tracks_between = 5;
    list.settings.track_ms = 4 * minute;
    EXPECT_EQ(TurnRule::of(list.settings.kind).turns(list, at(0))[0].starts_ms, at(0));
    list.songs[0].state = SongState::sung;
    list.songs[0].ended_ms = at(10);
    const auto turns = TurnRule::of(list.settings.kind).turns(list, at(12));
    EXPECT_EQ(turns[0].starts_ms, at(31));
    EXPECT_EQ(turns[1].starts_ms, at(31 + 4 + 21));
    EXPECT_EQ(TurnRule::of(list.settings.kind).turns(list, at(40))[0].starts_ms, at(40));
}

/// Checks that a skip gives the turn to the next singer, and that the song stays.
TEST(TurnRules, SkipKeepsTheSong) {
    SingerList list = three_singers();
    auto skip = TurnRule::of(TurnKind::rotation).skip(list, list.songs[0], at(1));
    EXPECT_EQ(skip.next, 2);
    EXPECT_FALSE(skip.queued_ms.has_value());
    list.settings.next = skip.next;
    EXPECT_EQ(order(list).front(), 21);
    EXPECT_EQ(order(list).size(), 5U);

    // In the order of arrival, the song goes behind all the others, also behind one with a later time.
    list = three_singers(TurnKind::arrival);
    skip = TurnRule::of(TurnKind::arrival).skip(list, list.songs[0], at(1));
    ASSERT_TRUE(skip.queued_ms.has_value());
    list.songs[0].queued_ms = *skip.queued_ms;
    EXPECT_EQ(order(list), (std::vector<SongId>{12, 31, 32, 21, 11}));
}

/// Checks the search for the singer after a singer.
TEST(SingerList, FindsTheSingerAfter) {
    SingerList list;
    EXPECT_EQ(list.singer_after(1), 0);
    add_singer(list);
    EXPECT_EQ(list.singer_after(1), 0);
    EXPECT_EQ(list.singer_after(7), 1);
    add_singer(list);
    EXPECT_EQ(list.singer_after(1), 2);
    EXPECT_EQ(list.singer_after(2), 1);
}

/// Checks that an empty list has no turns, and that an unknown rule is the rotation.
TEST(TurnRules, AcceptsAnEmptyListAndAnUnknownRule) {
    EXPECT_TRUE(order(SingerList{}).empty());
    EXPECT_EQ(&TurnRule::of(static_cast<TurnKind>(99)), &TurnRule::of(TurnKind::rotation));
}

/// Checks the rotation over a full night: nobody sings two times before the others sang one time.
TEST(TurnRules, RotationIsFairOverANight) {
    SingerList list;
    list.settings.change_ms = 0;
    for (int i = 0; i < 8; ++i) {
        const SingerId singer = add_singer(list);
        for (int song = 0; song < 5; ++song) {
            add_song(list, singer, song);
        }
    }
    std::vector<int> sung(8, 0);
    for (int turn = 0; turn < 40; ++turn) {
        const auto turns = TurnRule::of(TurnKind::rotation).turns(list, at(turn * 4));
        ASSERT_FALSE(turns.empty());
        const SongId id = turns.front().song->id;
        const SingerId singer = turns.front().singer->id;
        ++sung[static_cast<dc::usize>(singer - 1)];
        list.settings.next = list.singer_after(singer);
        for (SingerSong& s : list.songs) {
            s.state = s.id == id ? SongState::sung : s.state;
        }
        const auto [least, most] = std::minmax_element(sung.begin(), sung.end());
        EXPECT_LE(*most - *least, 1) << turn;
    }
}

}  // namespace
