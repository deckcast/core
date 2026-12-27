// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/change_tracked.hpp>

#include "db_test_util.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <utility>

namespace {

using dc::ErrorCode;
using dc::s64;
using dc::db::ChangeType;

constexpr dc::db::Migration steps[] = {
    {1, "one table", "CREATE TABLE lamp (id INTEGER PRIMARY KEY, name TEXT NOT NULL);"}};

/// The smallest store: one table with a name.
class LampStore : public dc::db::ChangeTracked {
public:
    /// Opens the store on a connection.
    static dc::Result<std::unique_ptr<LampStore>> open(std::unique_ptr<dc::db::Connection> connection) {
        auto opened = open_tracked(std::move(connection), "lamps", steps, "test");
        if (!opened) {
            return opened.error();
        }
        return std::unique_ptr<LampStore>(new LampStore(std::move(opened).value()));
    }

    /// Changes the name of a lamp.
    dc::Result<void> rename(s64 id, const char* name) {
        return logged_one("UPDATE lamp SET name = ? WHERE id = ?", {name, id}, "No such lamp.", "lamp", id,
                          ChangeType::update);
    }

private:
    /// Keeps the connection.
    explicit LampStore(Opened opened) : ChangeTracked(std::move(opened), "lamps") {}
};

/// Checks that a lock needs its row.
TEST(LockRow, NeedsTheRow) {
    auto db = dc::db::test::open_memory();
    ASSERT_TRUE(db->execute("CREATE TABLE lamp (id INTEGER); INSERT INTO lamp (id) VALUES (7)").ok());
    auto batch = dc::db::Batch::begin(*db);
    ASSERT_TRUE(batch.ok());
    EXPECT_TRUE(dc::db::lock_row(*db, "lamp", 7, "No such lamp.").ok());
    EXPECT_EQ(dc::db::lock_row(*db, "lamp", 8, "No such lamp.").error().code, ErrorCode::not_found);
}

/// Checks that a change and its log entry are written together.
TEST(ChangeTracked, RecordsTheChangeOfOneRow) {
    auto store = LampStore::open(dc::db::test::open_memory());
    ASSERT_TRUE(store.ok()) << store.error().message;
    auto& db = store.value()->connection();
    ASSERT_TRUE(db.execute("INSERT INTO lamp (id, name) VALUES (7, 'old')").ok());

    ASSERT_TRUE(store.value()->rename(7, "new").ok());

    auto batch = dc::db::ChangeReader().poll(db);
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    ASSERT_EQ(batch.value().changes.size(), 1U);
    const auto& change = batch.value().changes.front();
    EXPECT_EQ(change.module, "lamps");
    EXPECT_EQ(change.entity, "lamp");
    EXPECT_EQ(change.entity_id, 7);
    EXPECT_EQ(change.origin, "test");
}

/// Checks that a statement that changes no row writes no log entry.
TEST(ChangeTracked, MissingRowRecordsNothing) {
    auto store = LampStore::open(dc::db::test::open_memory());
    ASSERT_TRUE(store.ok()) << store.error().message;

    const auto renamed = store.value()->rename(1, "new");

    ASSERT_FALSE(renamed.ok());
    EXPECT_EQ(renamed.error().code, ErrorCode::not_found);
    EXPECT_FALSE(store.value()->connection().in_transaction());
    EXPECT_EQ(dc::db::latest_change_id(store.value()->connection()).value(), 0);
}

/// Checks that an empty connection gives an error and not a crash.
TEST(ChangeTracked, RefusesNoConnection) {
    const auto store = LampStore::open(nullptr);
    ASSERT_FALSE(store.ok());
    EXPECT_EQ(store.error().code, ErrorCode::invalid_argument);
}

}  // namespace
