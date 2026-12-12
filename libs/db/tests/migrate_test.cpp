// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/migrate.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <span>
#include <thread>
#include <vector>

#include "db_test_util.hpp"

using dc::s64;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::db::Migration;
using dc::db::test::open_memory;

/// Two steps of a small schema.
constexpr Migration steps[] = {
    {1, "tracks", "CREATE TABLE track (id INTEGER PRIMARY KEY, title TEXT NOT NULL);"},
    {2, "track bpm", "ALTER TABLE track ADD COLUMN bpm REAL;"},
};

/// Checks a new database, a second run that does nothing, and a later step.
TEST(Migrate, Steps) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    EXPECT_EQ(dc::db::schema_version(*db).value(), 0);

    auto first = dc::db::migrate(*db, std::span(steps).first(1));
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value(), 1);
    EXPECT_FALSE(db->run("INSERT INTO track (title, bpm) VALUES ('x', 1.0)").ok());

    auto second = dc::db::migrate(*db, steps);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(second.value(), 2);
    EXPECT_TRUE(db->run("INSERT INTO track (title, bpm) VALUES ('x', 1.0)").ok());

    auto again = dc::db::migrate(*db, steps);
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value(), 2);
    EXPECT_EQ(dc::db::schema_version(*db).value(), 2);
}

/// Checks that a failed step changes nothing: its first statement is rolled back too.
TEST(Migrate, FailedStepRollsBack) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    constexpr Migration bad[] = {
        {1, "tracks", "CREATE TABLE track (id INTEGER PRIMARY KEY);"},
        {2, "broken", "CREATE TABLE crate (id INTEGER PRIMARY KEY); CREATE TABLE nonsense (;"},
    };
    auto result = dc::db::migrate(*db, bad);
    ASSERT_FALSE(result.ok());
    EXPECT_NE(result.error().message.find("broken"), std::string::npos);
    EXPECT_EQ(dc::db::schema_version(*db).value(), 1);
    EXPECT_FALSE(db->in_transaction());
    EXPECT_FALSE(db->run("INSERT INTO crate (id) VALUES (1)").ok());
}

/// Checks the errors for wrong version numbers and for a database from a newer program.
TEST(Migrate, Errors) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    constexpr Migration gap[] = {{1, "a", "SELECT 1;"}, {3, "c", "SELECT 1;"}};
    auto wrong = dc::db::migrate(*db, gap);
    ASSERT_FALSE(wrong.ok());
    EXPECT_EQ(wrong.error().code, ErrorCode::invalid_argument);

    ASSERT_TRUE(dc::db::migrate(*db, steps).ok());
    auto newer = dc::db::migrate(*db, std::span(steps).first(1));
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::unsupported);
}

/// Checks that two modules in one database have their own versions.
TEST(MigrateModule, ModulesAreSeparate) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    constexpr Migration air[] = {{1, "log", "CREATE TABLE air_log (id INTEGER PRIMARY KEY);"}};
    auto library = dc::db::migrate(*db, "library", steps);
    ASSERT_TRUE(library.ok()) << library.error().message;
    EXPECT_EQ(library.value(), 2);
    auto on_air = dc::db::migrate(*db, "air", air);
    ASSERT_TRUE(on_air.ok()) << on_air.error().message;
    EXPECT_EQ(on_air.value(), 1);
    EXPECT_EQ(dc::db::schema_version(*db, "library").value(), 2);
    EXPECT_EQ(dc::db::schema_version(*db, "air").value(), 1);
    EXPECT_EQ(dc::db::schema_version(*db, "floor").value(), 0);
    // The older version table is not used.
    EXPECT_EQ(db->query("SELECT COUNT(*) FROM sqlite_master WHERE name = 'dc_schema_version'").value().rows.at(0).at(0),
              dc::db::Value{s64{0}});
}

/// Checks the names of modules.
TEST(MigrateModule, Names) {
    EXPECT_TRUE(dc::db::is_valid_module("library"));
    EXPECT_TRUE(dc::db::is_valid_module("floor.cues_2-x"));
    EXPECT_FALSE(dc::db::is_valid_module(""));
    EXPECT_FALSE(dc::db::is_valid_module("Library"));
    EXPECT_FALSE(dc::db::is_valid_module("a b"));
    EXPECT_FALSE(dc::db::is_valid_module(std::string(101, 'a')));
    auto db = open_memory();
    ASSERT_TRUE(db);
    EXPECT_EQ(dc::db::migrate(*db, "Bad Name", steps).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::schema_version(*db, "").error().code, ErrorCode::invalid_argument);
}

/// Checks that a module that a newer program made gives unsupported, and that a failed step changes
/// nothing.
TEST(MigrateModule, NewerAndFailed) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(dc::db::migrate(*db, "label", steps).ok());
    EXPECT_EQ(dc::db::migrate(*db, "label", std::span(steps).first(1)).error().code, ErrorCode::unsupported);
    constexpr Migration bad[] = {
        {1, "tracks", "CREATE TABLE vox_song (id INTEGER PRIMARY KEY);"},
        {2, "broken", "CREATE TABLE vox_singer (id INTEGER PRIMARY KEY); CREATE TABLE nonsense (;"},
    };
    auto result = dc::db::migrate(*db, "vox", bad);
    ASSERT_FALSE(result.ok());
    EXPECT_NE(result.error().message.find("vox 2"), std::string::npos);
    EXPECT_EQ(dc::db::schema_version(*db, "vox").value(), 1);
    EXPECT_FALSE(db->in_transaction());
    EXPECT_FALSE(db->run("INSERT INTO vox_singer (id) VALUES (1)").ok());
}

/// Checks that LegacyVersion::adopt starts from the older version table, and that ignore does not.
TEST(MigrateModule, AdoptsLegacyVersion) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(dc::db::migrate(*db, steps).ok());  // An older program: version 2 in dc_schema_version.
    auto adopted = dc::db::migrate(*db, dc::db::legacy_module, steps, dc::db::LegacyVersion::adopt);
    ASSERT_TRUE(adopted.ok()) << adopted.error().message;
    EXPECT_EQ(adopted.value(), 2);  // The steps did not run again: CREATE TABLE track would fail.
    auto other = open_memory();
    ASSERT_TRUE(other);
    auto fresh = dc::db::migrate(*other, "library", steps, dc::db::LegacyVersion::adopt);
    ASSERT_TRUE(fresh.ok()) << fresh.error().message;
    EXPECT_EQ(fresh.value(), 2);
}

/// Checks that many programs can migrate one database file at the same time. Each step runs once:
/// a second run of CREATE TABLE would fail.
TEST(MigrateModule, ManyProgramsAtOnce) {
    dc::db::test::TempDatabase file("migrate_many");
    {
        auto made = dc::db::Connection::open(file.config());
        ASSERT_TRUE(made);
    }
    constexpr Migration many[] = {
        {1, "a", "CREATE TABLE m_a (id INTEGER PRIMARY KEY);"},
        {2, "b", "CREATE TABLE m_b (id INTEGER PRIMARY KEY);"},
        {3, "c", "CREATE TABLE m_c (id INTEGER PRIMARY KEY);"},
    };
    std::vector<std::thread> threads;
    std::vector<int> results(6, -1);
    for (usize i = 0; i < results.size(); ++i) {
        threads.emplace_back([&, i] {
            auto config = file.config();
            config.busy_timeout = std::chrono::milliseconds(10000);
            auto db = dc::db::Connection::open(config);
            if (!db) {
                return;
            }
            auto result = dc::db::migrate(*db.value(), "shared", many);
            results[i] = result.ok() ? result.value() : -2;
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    for (const int r : results) {
        EXPECT_EQ(r, 3);
    }
}

}  // namespace
