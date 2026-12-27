// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
/// @file
/// Benchmarks of the room: the view that the page reads each second, and a change that goes to all the screens.

#include <deckcast/venue_screens/room_screens.hpp>

#include <benchmark/benchmark.h>

#include <string>

#include "database_file.hpp"
#include "room_fixture.hpp"

namespace dc::venue_screens {
namespace {

/// A room with 16 screens that show the lyrics of a song.
struct BusyRoom {
    /// Pairs the screens.
    BusyRoom() {
        for (int i = 0; i < 16; ++i) {
            room.pair("Screen " + std::to_string(i));
        }
        room.screens->set_lyrics(client::ZoneContent(test_lyrics()));
    }

    db::test::DatabaseFile file{"venue_screens_bench"};
    test::Room room{file.config()};
};

/// Reads the view with no change, as the page does each second.
void BM_RoomView(benchmark::State& state) {
    BusyRoom busy;
    for (auto _ : state) {
        benchmark::DoNotOptimize(busy.room.screens->view(1000));
    }
}
BENCHMARK(BM_RoomView)->Unit(benchmark::kMicrosecond);

/// Gives all the screens a new message.
void BM_RoomMessage(benchmark::State& state) {
    BusyRoom busy;
    s64 number = 0;
    for (auto _ : state) {
        busy.room.screens->send({"Last orders", std::to_string(++number)}, "", 0);
    }
}
BENCHMARK(BM_RoomMessage)->Unit(benchmark::kMicrosecond);

}  // namespace
}  // namespace dc::venue_screens
