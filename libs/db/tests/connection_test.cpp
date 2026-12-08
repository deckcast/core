// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/connection.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <string>

#include "db_test_util.hpp"

namespace {

using dc::ErrorCode;
using dc::db::Blob;
using dc::db::Connection;
using dc::db::Value;
using dc::db::test::open_memory;
using dc::db::test::TempDatabase;

/// Checks the back-end names, and that a back end that is not in this build gives "unsupported".
TEST(Db, Backends) {
    EXPECT_STREQ(dc::db::to_string(dc::db::Backend::sqlite), "SQLite");
    EXPECT_STREQ(dc::db::to_string(dc::db::Backend::sqlserver), "SQL Server");
    EXPECT_TRUE(dc::db::has_backend(dc::db::Backend::sqlite));

    for (const auto backend :
         {dc::db::Backend::mysql, dc::db::Backend::postgresql, dc::db::Backend::sqlserver, dc::db::Backend::firebird}) {
        if (dc::db::has_backend(backend)) {
            continue;
        }
        dc::db::Config config;
        config.backend = backend;
        const auto c = Connection::open(config);
        ASSERT_FALSE(c.ok());
        EXPECT_EQ(c.error().code, ErrorCode::unsupported) << dc::db::to_string(backend);
    }
}

/// Checks that each value type goes in and comes back with the same type and value.
TEST(Db, ValueTypes) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->execute("CREATE TABLE t (v)").ok());

    const Blob blob{std::byte{0}, std::byte{1}, std::byte{0xff}};
    const Value values[] = {nullptr, std::int64_t{-9007199254740993}, 3.25, std::string("Tëst ♫ \0 end", 15), blob,
                            Blob{}};
    for (const Value& v : values) {
        auto inserted = db->run("INSERT INTO t (v) VALUES (?)", {v});
        ASSERT_TRUE(inserted.ok()) << inserted.error().message;
        EXPECT_EQ(inserted.value(), 1);
    }
    auto rows = db->query("SELECT v FROM t ORDER BY rowid");
    ASSERT_TRUE(rows.ok()) << rows.error().message;
    ASSERT_EQ(rows.value().columns, std::vector<std::string>{"v"});
    ASSERT_EQ(rows.value().rows.size(), std::size(values));
    for (std::size_t i = 0; i < std::size(values); ++i) {
        EXPECT_EQ(rows.value().rows[i][0], values[i]) << "row " << i;
    }
}

/// Checks a prepared statement that runs more than one time, and the typed column functions.
TEST(Db, PreparedStatement) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->execute("CREATE TABLE track (id INTEGER PRIMARY KEY, title TEXT, bpm REAL)").ok());

    auto insert = db->prepare("INSERT INTO track (title, bpm) VALUES (?, ?)");
    ASSERT_TRUE(insert.ok()) << insert.error().message;
    for (int i = 0; i < 3; ++i) {
        const Value args[] = {std::string("Track ") + std::to_string(i), 120.0 + i};
        ASSERT_TRUE(insert.value()->bind_all(args).ok());
        auto done = insert.value()->step();
        ASSERT_TRUE(done.ok());
        EXPECT_FALSE(done.value());
        EXPECT_EQ(db->last_insert_id(), i + 1);
        ASSERT_TRUE(insert.value()->reset().ok());
    }

    auto select = db->prepare("SELECT id, title, bpm, NULL AS empty FROM track WHERE bpm > ? ORDER BY id");
    ASSERT_TRUE(select.ok()) << select.error().message;
    auto& s = *select.value();
    ASSERT_TRUE(s.bind(1, 120.5).ok());
    EXPECT_EQ(s.column_count(), 4);
    EXPECT_EQ(s.column_name(1), "title");
    ASSERT_TRUE(s.step().value());
    EXPECT_EQ(s.column_int(0), 2);
    EXPECT_EQ(s.column_text(1), "Track 1");
    EXPECT_DOUBLE_EQ(s.column_double(2), 121.0);
    EXPECT_TRUE(s.is_null(3));
    EXPECT_EQ(s.column_text(3), "");
    EXPECT_EQ(s.column_text(0), "2");
    ASSERT_TRUE(s.step().value());
    EXPECT_EQ(s.column_int(0), 3);
    EXPECT_FALSE(s.step().value());
}

/// Checks changes() after an UPDATE that changes more than one row.
TEST(Db, Changes) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->execute("CREATE TABLE t (a INTEGER); INSERT INTO t VALUES (1), (2), (3);").ok());
    auto changed = db->run("UPDATE t SET a = a + 10 WHERE a >= ?", {std::int64_t{2}});
    ASSERT_TRUE(changed.ok());
    EXPECT_EQ(changed.value(), 2);
}

/// Checks the error codes of the common failures.
TEST(Db, Errors) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->execute("CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE)").ok());

    const auto syntax = db->prepare("SELEC 1");
    ASSERT_FALSE(syntax.ok());
    EXPECT_EQ(syntax.error().code, ErrorCode::invalid_argument);

    const auto two = db->prepare("SELECT 1; SELECT 2");
    ASSERT_FALSE(two.ok());
    EXPECT_EQ(two.error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(db->prepare("SELECT 1;  \n").ok());

    ASSERT_TRUE(db->run("INSERT INTO t (name) VALUES (?)", {std::string("a")}).ok());
    const auto duplicate = db->run("INSERT INTO t (name) VALUES (?)", {std::string("a")});
    ASSERT_FALSE(duplicate.ok());
    EXPECT_EQ(duplicate.error().code, ErrorCode::conflict);

    auto statement = db->prepare("SELECT ?");
    ASSERT_TRUE(statement.ok());
    const auto range = statement.value()->bind(5, std::int64_t{1});
    ASSERT_FALSE(range.ok());
    EXPECT_EQ(range.error().code, ErrorCode::invalid_argument);

    EXPECT_FALSE(db->execute("DROP TABLE missing").ok());
}

/// Checks that foreign keys are on.
TEST(Db, ForeignKeys) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->execute("CREATE TABLE parent (id INTEGER PRIMARY KEY);"
                            "CREATE TABLE child (parent_id INTEGER REFERENCES parent(id));")
                    .ok());
    const auto orphan = db->run("INSERT INTO child VALUES (?)", {std::int64_t{42}});
    ASSERT_FALSE(orphan.ok());
    EXPECT_EQ(orphan.error().code, ErrorCode::conflict);
}

/// Checks commit, rollback, and the rollback in the destructor of Transaction.
TEST(Db, Transactions) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(db->execute("CREATE TABLE t (a INTEGER)").ok());
    const auto count = [&db] { return std::get<std::int64_t>(db->query("SELECT COUNT(*) FROM t").value().rows[0][0]); };

    {
        auto t = dc::db::Transaction::begin(*db);
        ASSERT_TRUE(t.ok());
        EXPECT_TRUE(db->in_transaction());
        ASSERT_TRUE(db->run("INSERT INTO t VALUES (1)").ok());
        ASSERT_TRUE(t.value().commit().ok());
        EXPECT_FALSE(t.value().commit().ok());
    }
    EXPECT_FALSE(db->in_transaction());
    EXPECT_EQ(count(), 1);

    {
        auto t = dc::db::Transaction::begin(*db);
        ASSERT_TRUE(t.ok());
        ASSERT_TRUE(db->run("INSERT INTO t VALUES (2)").ok());
        // No commit: the destructor rolls back.
    }
    EXPECT_FALSE(db->in_transaction());
    EXPECT_EQ(count(), 1);

    {
        auto t = dc::db::Transaction::begin(*db);
        ASSERT_TRUE(t.ok());
        ASSERT_TRUE(db->run("INSERT INTO t VALUES (3)").ok());
        ASSERT_TRUE(t.value().rollback().ok());
    }
    EXPECT_EQ(count(), 1);
}

/// Checks a database file: WAL mode, data that stays after the connection closes, and read-only mode.
TEST(Db, File) {
    const TempDatabase file("file");
    {
        auto db = Connection::open(file.config());
        ASSERT_TRUE(db.ok()) << db.error().message;
        const auto mode = db.value()->query("PRAGMA journal_mode");
        ASSERT_TRUE(mode.ok());
        EXPECT_EQ(std::get<std::string>(mode.value().rows[0][0]), "wal");
        ASSERT_TRUE(db.value()->execute("CREATE TABLE t (name TEXT); INSERT INTO t VALUES ('kept');").ok());
    }
    auto config = file.config();
    config.read_only = true;
    auto db = Connection::open(config);
    ASSERT_TRUE(db.ok()) << db.error().message;
    const auto rows = db.value()->query("SELECT name FROM t");
    ASSERT_TRUE(rows.ok());
    EXPECT_EQ(std::get<std::string>(rows.value().rows[0][0]), "kept");
    const auto write = db.value()->run("INSERT INTO t VALUES ('no')");
    ASSERT_FALSE(write.ok());
    EXPECT_EQ(write.error().code, ErrorCode::io);
}

/// Checks the errors for a missing file without create, and for a file that is not a database.
TEST(Db, OpenErrors) {
    const TempDatabase missing("missing");
    auto config = missing.config();
    config.create = false;
    const auto none = Connection::open(config);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::not_found);

    const TempDatabase text("text");
    std::ofstream(text.path()) << "This is a text file, and it is long enough to have a header of 100 bytes. "
                                  "SQLite reads the header and stops.";
    const auto bad = Connection::open(text.config());
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::io);
}

/// Checks that the path can have characters that are not ASCII.
TEST(Db, UnicodePath) {
    const TempDatabase file(std::filesystem::path(u8"\u00fcn\u00efc\u00f6d\u00e9_\u266b"));
    auto db = Connection::open(file.config());
    ASSERT_TRUE(db.ok()) << db.error().message;
    EXPECT_TRUE(std::filesystem::exists(file.path()));
}

}  // namespace
