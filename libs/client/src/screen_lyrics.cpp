// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/screen_lyrics.hpp>
#include <deckcast/net/lyrics.hpp>

#include <algorithm>
#include <chrono>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace dc::client {

namespace {

/// The longest time that a line stays lit when the text does not give its end, in seconds.
constexpr f64 longest_line = 8.0;

/// Gives a time in seconds. A time before the start of the song is the start.
f64 seconds(std::chrono::milliseconds time) noexcept {
    return (std::max)(static_cast<f64>(time.count()) / 1000.0, 0.0);
}

/// Splits a line at its spaces and gives the words equal times.
std::vector<ScreenWord> equal_words(const std::string& text, f64 start, f64 end) {
    std::vector<ScreenWord> words;
    std::istringstream in(text);
    for (std::string word; in >> word;) {
        words.push_back({std::move(word), 0.0});
    }
    for (usize i = 0; i < words.size(); ++i) {
        words[i].start = start + (end - start) * static_cast<f64>(i) / static_cast<f64>(words.size());
    }
    return words;
}

}  // namespace

/// Puts all the times in order, because a screen refuses times that go back.
LyricsContent lyrics_from_lrc(std::string_view lrc) {
    const std::vector<net::LyricLine> lines = net::parse_lrc(lrc);
    LyricsContent out;
    f64 last = 0.0;
    for (usize i = 0; i < lines.size(); ++i) {
        const net::LyricLine& line = lines[i];
        if (line.text.empty()) {
            continue;
        }
        const f64 start = seconds(line.time);
        f64 end = line.end ? seconds(*line.end) : start + longest_line;
        if (i + 1 < lines.size()) {
            end = (std::min)(end, seconds(lines[i + 1].time));
        }
        ScreenLyricLine made;
        if (line.words.empty()) {
            made.words = equal_words(line.text, start, end);
        }
        for (const net::LyricWord& word : line.words) {
            made.words.push_back({word.text, seconds(word.time)});
        }
        for (ScreenWord& word : made.words) {
            word.start = last = (std::max)(word.start, last);
        }
        made.end = last = (std::max)(end, last);
        out.lines.push_back(std::move(made));
    }
    return out;
}

}  // namespace dc::client
