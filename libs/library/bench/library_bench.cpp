// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/library.hpp>

#include <benchmark/benchmark.h>

#include <memory>
#include <string>

namespace {

/// Words for the generated titles and artists.
constexpr const char* words[] = {"deep", "night", "acid",  "dub",   "sunrise", "groove", "echo",  "machine",
                                 "soul", "city",  "dream", "storm", "pulse",   "river",  "glass", "neon"};

/// Makes a generated track with two title words and one artist word.
dc::library::Track make_track(int i) {
    dc::library::Track t;
    t.path = "/music/" + std::to_string(i) + ".flac";
    t.title = std::string(words[i % 16]) + " " + words[(i / 16) % 16];
    t.artist = std::string("artist ") + words[(i / 256) % 16];
    t.genre = "Techno";
    t.bpm = 120.0 + i % 20;
    return t;
}

/// Opens a library in memory with n tracks.
std::unique_ptr<dc::library::Library> make_library(int n) {
    auto lib = std::move(dc::library::Library::open(dc::db::Config{})).value();
    auto t = dc::db::Transaction::begin(lib->connection());
    for (int i = 0; i < n; ++i) {
        (void)lib->add_track(make_track(i));
    }
    (void)t.value().commit();
    return lib;
}

/// Measures add_track() in one transaction, with the search index, as an import does.
void BM_AddTracks(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();
        auto lib = std::move(dc::library::Library::open(dc::db::Config{})).value();
        state.ResumeTiming();
        auto t = dc::db::Transaction::begin(lib->connection());
        for (int i = 0; i < 1000; ++i) {
            (void)lib->add_track(make_track(i));
        }
        (void)t.value().commit();
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_AddTracks);

/// Measures a two-word search in 20,000 tracks, as a user types it.
void BM_Search(benchmark::State& state) {
    auto lib = make_library(20000);
    for (auto _ : state) {
        auto r = lib->search("acid ni");
        benchmark::DoNotOptimize(r);
    }
}
BENCHMARK(BM_Search);

/// Measures find_track() by ID.
void BM_FindTrack(benchmark::State& state) {
    auto lib = make_library(20000);
    dc::library::TrackId id = 1;
    for (auto _ : state) {
        auto t = lib->find_track(id);
        benchmark::DoNotOptimize(t);
        id = id % 20000 + 1;
    }
}
BENCHMARK(BM_FindTrack);

}  // namespace
