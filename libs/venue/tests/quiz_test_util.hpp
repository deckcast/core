// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Synthetic questions and songs for the tests and the benchmarks of the quiz.

#include <deckcast/venue/quiz.hpp>
#include <deckcast/venue/quiz_source.hpp>

#include <random>
#include <string>
#include <utility>
#include <vector>

namespace dc::venue::test {

/// Gives a question whose right answer is the second one of four. It has a song.
inline QuizQuestion quiz_question(std::string text) {
    QuizQuestion q;
    q.kind = QuizKind::title;
    q.text = std::move(text);
    q.choices = {"One", "Two", "Three", "Four"};
    q.right = 1;
    q.clip = {7, "Two", "Artist", 1000, 16'000};
    q.answer_ms = 10'000;
    return q;
}

/// Gives n songs of 20 styles from 1960 to 2025, with about five songs for each artist. Each tenth song has lyrics and
/// a film. The same n gives the same songs.
inline std::vector<QuizSong> quiz_songs(usize n) {
    std::mt19937 random(static_cast<u32>(n));
    std::vector<QuizSong> songs(n);
    for (usize i = 0; i < n; ++i) {
        QuizSong& song = songs[i];
        const std::string number = std::to_string(i + 1);
        song.track = static_cast<s64>(i) + 1;
        song.title = "Song " + number;
        song.artist = "Artist " + std::to_string(random() % (n / 5 + 1));
        song.length_ms = 200'000;
        song.year = 1960 + static_cast<s64>(random() % 66);
        song.genre = "Style " + std::to_string(random() % 20);
        if (i % 10 == 0) {
            song.film = "Film " + number;
            song.lyric = {"Line " + number, "Next " + number, 30'000, 40'000};
        }
    }
    return songs;
}

}  // namespace dc::venue::test
