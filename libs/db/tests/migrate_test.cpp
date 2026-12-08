// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/migrate.hpp>

#include <gtest/gtest.h>

#include <span>

#include "db_test_util.hpp"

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

}  // namespace
