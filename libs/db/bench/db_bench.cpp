// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/connection.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <memory>
#include <string>

namespace {

/// Opens a database in memory with a track table, as the library has.
std::unique_ptr<dc::db::Connection> make_db() {
    auto db = std::move(dc::db::Connection::open(dc::db::Config{})).value();
    (void)db->execute(
        "CREATE TABLE track (id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE, title TEXT, artist TEXT, bpm REAL)");
    return db;
}

/// Measures inserts of 1000 tracks with one prepared statement in one transaction, as a library
/// import does.
void BM_InsertTracks(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();
        auto db = make_db();
        state.ResumeTiming();
        auto t = dc::db::Transaction::begin(*db);
        auto insert =
            std::move(db->prepare("INSERT INTO track (path, title, artist, bpm) VALUES (?, ?, ?, ?)")).value();
        for (std::int64_t i = 0; i < 1000; ++i) {
            const dc::db::Value values[] = {"/music/" + std::to_string(i) + ".flac", std::string("Title"),
                                            std::string("Artist"), 120.0};
            (void)insert->bind_all(values);
            (void)insert->step();
            (void)insert->reset();
        }
        insert.reset();
        (void)t.value().commit();
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_InsertTracks);

/// Measures a lookup of one track by its path, with a prepared statement that runs again.
void BM_SelectByPath(benchmark::State& state) {
    auto db = make_db();
    for (std::int64_t i = 0; i < 10000; ++i) {
        (void)db->run("INSERT INTO track (path, title) VALUES (?, 'x')", {"/music/" + std::to_string(i) + ".flac"});
    }
    auto select = std::move(db->prepare("SELECT id, title FROM track WHERE path = ?")).value();
    std::int64_t i = 0;
    for (auto _ : state) {
        (void)select->bind(1, "/music/" + std::to_string(i++ % 10000) + ".flac");
        auto row = select->step();
        benchmark::DoNotOptimize(select->column_int(0));
        benchmark::DoNotOptimize(row);
        (void)select->reset();
    }
}
BENCHMARK(BM_SelectByPath);

}  // namespace
