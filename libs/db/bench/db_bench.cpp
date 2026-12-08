// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/connection.hpp>

#include <benchmark/benchmark.h>

#include "common.hpp"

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

/// Measures the change of "?" to "$n" that each PostgreSQL prepare does.
void BM_NumberedParameters(benchmark::State& state) {
    const std::string sql =
        "INSERT INTO track (path, title, artist, album, genre, bpm, musical_key, duration_ms, rating, comment) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'it''s ?') -- a comment?";
    for (auto _ : state) {
        int count = 0;
        benchmark::DoNotOptimize(dc::db::detail::numbered_parameters(sql, count));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(sql.size()));
}
BENCHMARK(BM_NumberedParameters);

/// Measures the UTF-8 to UTF-16 conversion and back that SQL Server does for each text value.
void BM_Utf16RoundTrip(benchmark::State& state) {
    std::string text;
    for (int i = 0; i < 32; ++i) {
        text += "Caf\xC3\xA9 del Mar \xE2\x99\xAB ";
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::db::detail::utf16_to_utf8(dc::db::detail::utf8_to_utf16(text)));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(text.size()));
}
BENCHMARK(BM_Utf16RoundTrip);

/// Measures the split of a schema script that each Firebird execute() does.
void BM_SplitStatements(benchmark::State& state) {
    std::string script;
    for (int i = 0; i < 20; ++i) {
        script += "CREATE TABLE t" + std::to_string(i) +
                  " (id BIGINT PRIMARY KEY, title VARCHAR(200), note VARCHAR(10) DEFAULT 'a;b');\n";
        script += "CREATE TRIGGER t" + std::to_string(i) +
                  "_bi FOR t BEFORE INSERT AS BEGIN IF (NEW.id IS NULL) THEN NEW.id = 1; END;\n";
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::db::detail::split_statements(script));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(script.size()));
}
BENCHMARK(BM_SplitStatements);

}  // namespace
