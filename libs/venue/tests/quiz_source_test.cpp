// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz_source.hpp>

#include "quiz_test_util.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace dc::venue;
using dc::s64;
using dc::usize;
using dc::venue::test::quiz_songs;

/// Checks that each kind makes complete questions, with the right answer of the song and four different answers.
TEST(QuestionSource, EachKindIsCorrect) {
    const QuizSongs songs(quiz_songs(500));
    std::mt19937 random(1);
    for (const QuizKind kind : {QuizKind::title, QuizKind::artist, QuizKind::year, QuizKind::lyric, QuizKind::film}) {
        const QuestionSource* source = QuestionSource::of(kind);
        ASSERT_NE(source, nullptr);
        EXPECT_EQ(source->kind(), kind);
        std::set<s64> places;
        usize made = 0;
        for (usize i = 0; i < songs.songs().size(); ++i) {
            const auto q = source->make(songs, i, 15'000, random);
            const QuizSong& song = songs.songs()[i];
            if (!q) {
                EXPECT_TRUE(song.film.empty()) << "Only the lyrics and the film can be missing.";
                continue;
            }
            ++made;
            const std::map<QuizKind, std::string> answers{{QuizKind::title, song.title},
                                                          {QuizKind::artist, song.artist},
                                                          {QuizKind::year, std::to_string(song.year)},
                                                          {QuizKind::lyric, song.lyric.next},
                                                          {QuizKind::film, song.film}};
            EXPECT_EQ(q->choices.at(static_cast<usize>(q->right)), answers.at(kind));
            EXPECT_EQ(std::set<std::string>(q->choices.begin(), q->choices.end()).size(), 4U);
            EXPECT_EQ(q->clip.track, song.track);
            EXPECT_LE(q->clip.to_ms, song.length_ms);
            EXPECT_EQ(q->kind, kind);
            places.insert(q->right);
        }
        EXPECT_GE(made, 50U);
        EXPECT_EQ(places.size(), 4U) << "The right answer must not always have the same place.";
    }
    EXPECT_EQ(QuestionSource::of(QuizKind::written), nullptr);
}

/// Checks that the wrong answers come from the same style and from years that are near.
TEST(QuestionSource, WrongAnswersAreSimilar) {
    const QuizSongs songs(quiz_songs(5000));
    std::map<std::string, const QuizSong*> by_title;
    for (const QuizSong& song : songs.songs()) {
        by_title[song.title] = &song;
    }
    std::mt19937 random(2);
    for (usize i = 0; i < songs.songs().size(); i += 50) {
        const auto q = QuestionSource::of(QuizKind::title)->make(songs, i, 15'000, random);
        ASSERT_TRUE(q.has_value());
        for (const std::string& title : q->choices) {
            EXPECT_EQ(by_title.at(title)->genre, songs.songs()[i].genre);
            EXPECT_LE(std::abs(by_title.at(title)->year - songs.songs()[i].year), 8);
        }
    }
}

/// Checks that no year is after the newest song.
TEST(QuestionSource, NoYearIsInTheFuture) {
    std::vector<QuizSong> list = quiz_songs(50);
    for (QuizSong& song : list) {
        song.year = 2020 + song.track % 3;
    }
    const QuizSongs songs(std::move(list));
    std::mt19937 random(3);
    for (usize i = 0; i < songs.songs().size(); ++i) {
        const auto q = QuestionSource::of(QuizKind::year)->make(songs, i, 15'000, random);
        ASSERT_TRUE(q.has_value());
        EXPECT_TRUE(std::ranges::is_sorted(q->choices));
        EXPECT_LE(q->choices.back(), "2022");
    }
}

/// Checks a list that cannot give wrong answers, and a text that is too long for the database.
TEST(QuestionSource, NotEnoughWrongAnswers) {
    std::vector<QuizSong> list = quiz_songs(20);
    for (QuizSong& song : list) {
        song.artist = song.track % 2 == 0 ? "ABBA" : "abba ";
    }
    list[0].title.assign(300, 'x');
    list[1].title.clear();
    const QuizSongs songs(std::move(list));
    EXPECT_EQ(songs.songs().size(), 19U);
    std::mt19937 random(4);
    for (usize i = 0; i < songs.songs().size(); ++i) {
        EXPECT_FALSE(QuestionSource::of(QuizKind::artist)->make(songs, i, 15'000, random).has_value());
        EXPECT_EQ(QuestionSource::of(QuizKind::title)->make(songs, i, 15'000, random).has_value(),
                  songs.songs()[i].title.size() < 300);
    }
}

/// Checks the part of the song: the chorus, a short song, and the lyrics that stop before the answer.
TEST(QuestionSource, ThePartOfTheSong) {
    std::vector<QuizSong> list = quiz_songs(4);
    for (QuizSong& song : list) {
        song.lyric = {"Line", "Next " + song.title, 30'000, 40'000};
        song.start_ms = song.track == 1 ? 61'000 : 0;
        song.length_ms = song.track == 2 ? 10'000 : 180'000;
    }
    const QuizSongs songs(std::move(list));
    std::mt19937 random(5);
    for (usize i = 0; i < 4; ++i) {
        const s64 track = songs.songs()[i].track;
        const auto title = QuestionSource::of(QuizKind::title)->make(songs, i, 15'000, random);
        ASSERT_TRUE(title.has_value());
        EXPECT_EQ(title->clip.from_ms, track == 1 ? 61'000 : track == 2 ? 0 : 60'000);
        const auto lyric = QuestionSource::of(QuizKind::lyric)->make(songs, i, 15'000, random);
        ASSERT_TRUE(lyric.has_value());
        EXPECT_EQ(lyric->clip.to_ms, 40'000);
        EXPECT_EQ(lyric->text, "Finish the lyric: Line");
    }
}

/// Checks a round: the number, the kinds in turn, no song two times, and the songs that the program refuses.
TEST(MakeQuestions, ARound) {
    const QuizSongs songs(quiz_songs(300));
    RoundOptions options;
    options.questions = 12;
    options.permits = [](const QuizSong& song) { return song.track % 2 == 0; };
    const auto questions = make_questions(songs, options, 6);
    ASSERT_EQ(questions.size(), 12U);
    std::set<s64> tracks;
    for (usize i = 0; i < questions.size(); ++i) {
        EXPECT_EQ(questions[i].kind, options.kinds[i % 3]);
        EXPECT_EQ(questions[i].clip.track % 2, 0);
        tracks.insert(questions[i].clip.track);
    }
    EXPECT_EQ(tracks.size(), 12U);
    options.questions = 1000;
    EXPECT_EQ(make_questions(songs, options, 6).size(), 150U);
    options.kinds.clear();
    EXPECT_TRUE(make_questions(songs, options, 6).empty());
    EXPECT_TRUE(make_questions(QuizSongs({}), {}, 6).empty());
}

}  // namespace
