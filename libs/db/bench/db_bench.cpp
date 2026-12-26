// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>
#include <deckcast/db/pool.hpp>

#include <benchmark/benchmark.h>

#include "common.hpp"

#include <cstdint>
#include <memory>
#include <string>

using dc::s64;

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
        for (s64 i = 0; i < 1000; ++i) {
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

/// Measures the recording of 1000 changes in one transaction, as a library import with the change
/// log does.
void BM_RecordChanges(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();
        auto db = make_db();
        auto log = std::move(dc::db::ChangeLog::open(*db, "bench")).value();
        state.ResumeTiming();
        auto t = dc::db::Transaction::begin(*db);
        for (s64 i = 0; i < 1000; ++i) {
            (void)log.record("library", "track", i, dc::db::ChangeType::insert);
        }
        (void)t.value().commit();
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_RecordChanges);

/// Measures a poll of a reader that is up to date, as each program does about once a second. The
/// log holds 10000 changes.
void BM_PollNoChanges(benchmark::State& state) {
    auto db = make_db();
    auto log = std::move(dc::db::ChangeLog::open(*db, "bench")).value();
    {
        auto t = dc::db::Transaction::begin(*db);
        for (s64 i = 0; i < 10000; ++i) {
            (void)log.record("library", "track", i, dc::db::ChangeType::update);
        }
        (void)t.value().commit();
    }
    dc::db::ChangeReader reader(dc::db::latest_change_id(*db).value());
    for (auto _ : state) {
        auto batch = reader.poll(*db);
        benchmark::DoNotOptimize(batch);
    }
}
BENCHMARK(BM_PollNoChanges);

/// Measures a poll that reads 1000 new changes.
void BM_Poll1000Changes(benchmark::State& state) {
    auto db = make_db();
    auto log = std::move(dc::db::ChangeLog::open(*db, "bench")).value();
    {
        auto t = dc::db::Transaction::begin(*db);
        for (s64 i = 0; i < 1000; ++i) {
            (void)log.record("library", "track", i, dc::db::ChangeType::update);
        }
        (void)t.value().commit();
    }
    for (auto _ : state) {
        dc::db::ChangeReader reader;
        auto batch = reader.poll(*db, 1000);
        benchmark::DoNotOptimize(batch);
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_Poll1000Changes);

/// Measures a migrate() of a module that is up to date, as each program does when it starts.
void BM_MigrateUpToDate(benchmark::State& state) {
    auto db = make_db();
    constexpr dc::db::Migration steps[] = {{1, "a", "CREATE TABLE bench_a (id INTEGER PRIMARY KEY);"},
                                           {2, "b", "CREATE TABLE bench_b (id INTEGER PRIMARY KEY);"}};
    (void)dc::db::migrate(*db, "bench", steps);
    for (auto _ : state) {
        auto version = dc::db::migrate(*db, "bench", steps);
        benchmark::DoNotOptimize(version);
    }
}
BENCHMARK(BM_MigrateUpToDate);

/// Measures a lookup of one track by its path, with a prepared statement that runs again.
void BM_SelectByPath(benchmark::State& state) {
    auto db = make_db();
    for (s64 i = 0; i < 10000; ++i) {
        (void)db->run("INSERT INTO track (path, title) VALUES (?, 'x')", {"/music/" + std::to_string(i) + ".flac"});
    }
    auto select = std::move(db->prepare("SELECT id, title FROM track WHERE path = ?")).value();
    s64 i = 0;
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
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(sql.size()));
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
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(text.size()));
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
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(script.size()));
}
BENCHMARK(BM_SplitStatements);

/// Measures the lease of an idle connection, which a server does for each request.
void BM_PoolLease(benchmark::State& state) {
    const auto pool = std::move(dc::db::ConnectionPool::create(dc::db::Config{}, 1)).value();
    for (auto _ : state) {
        const auto lease = pool->acquire();
        benchmark::DoNotOptimize(&lease);
    }
}
BENCHMARK(BM_PoolLease);

}  // namespace
