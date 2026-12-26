// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/karaoke_layout.hpp>
#include <deckcast/client/screen_message.hpp>

#include <benchmark/benchmark.h>

#include <string>

namespace dc::client {
namespace {

/// Makes the layout of a long song: a video and 100 lines with 8 words. A program sends it to each screen.
ScreenLayout song_layout() {
    LyricsContent lyrics;
    for (int i = 0; i < 100; ++i) {
        ScreenLyricLine line;
        for (int w = 0; w < 8; ++w) {
            line.words.push_back({"word" + std::to_string(w), i * 3.0 + w * 0.3});
        }
        line.end = i * 3.0 + 2.8;
        lyrics.lines.push_back(std::move(line));
    }
    return {1, karaoke_zones({}, VideoContent{{MediaPlace::stream, "udp://239.1.1.1:5000"}, std::nullopt},
                             std::move(lyrics))};
}

/// Writes the layout, one time for each change.
void BM_WriteLayout(benchmark::State& state) {
    const ScreenLayout layout = song_layout();
    usize bytes = 0;
    for (auto _ : state) {
        bytes += to_message(layout).size();
    }
    state.SetBytesProcessed(static_cast<s64>(bytes));
}
BENCHMARK(BM_WriteLayout);

/// Reads the layout on the screen.
void BM_ReadLayout(benchmark::State& state) {
    const std::string message = to_message(song_layout());
    for (auto _ : state) {
        benchmark::DoNotOptimize(read_screen_message(message));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(message.size()));
}
BENCHMARK(BM_ReadLayout);

/// Writes and reads the time of the song.
void BM_SongTime(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(read_screen_message(to_message(SongTime{12.5, 1'790'000'000'123'456'789, 1.0})));
    }
}
BENCHMARK(BM_SongTime);

}  // namespace
}  // namespace dc::client
