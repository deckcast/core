// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/migrate.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <limits>
#include <memory>

#include "db_test_util.hpp"

using dc::s64;

namespace {

using dc::db::ChangeLog;
using dc::db::ChangeReader;
using dc::db::ChangeType;
using dc::db::test::open_memory;

/// Checks that a reader gets each change once, in order, with its fields.
TEST(Changes, RecordAndPoll) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    auto log = ChangeLog::open(*db, "ripper");
    ASSERT_TRUE(log.ok()) << log.error().message;
    EXPECT_EQ(dc::db::schema_version(*db, dc::db::change_log_module).value(), 1);
    EXPECT_EQ(dc::db::latest_change_id(*db).value(), 0);

    ChangeReader reader(dc::db::latest_change_id(*db).value());
    ASSERT_TRUE(log.value().record("library", "track", 7, ChangeType::insert).ok());
    ASSERT_TRUE(log.value().record("library", "track", 7, ChangeType::update).ok());
    auto batch = reader.poll(*db);
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    ASSERT_EQ(batch.value().changes.size(), 2U);
    EXPECT_FALSE(batch.value().reload);
    const auto& c = batch.value().changes[0];
    EXPECT_EQ(c.module, "library");
    EXPECT_EQ(c.entity, "track");
    EXPECT_EQ(c.entity_id, 7);
    EXPECT_EQ(c.type, ChangeType::insert);
    EXPECT_EQ(c.origin, "ripper");
    EXPECT_GT(c.changed_at_ms, 0);
    EXPECT_EQ(batch.value().changes[1].type, ChangeType::update);
    EXPECT_EQ(reader.position(), batch.value().changes[1].id);

    auto empty = reader.poll(*db);
    ASSERT_TRUE(empty.ok());
    EXPECT_TRUE(empty.value().changes.empty());

    // A second open of the log does not make the table again.
    EXPECT_TRUE(ChangeLog::open(*db, "floor").ok());
}

/// Checks that poll() gives at most the limit, and the rest on the next call.
TEST(Changes, Limit) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    auto log = ChangeLog::open(*db, "label");
    ASSERT_TRUE(log.ok());
    for (int i = 1; i <= 5; ++i) {
        ASSERT_TRUE(log.value().record("library", "track", i, ChangeType::update).ok());
    }
    ChangeReader reader;
    EXPECT_EQ(reader.poll(*db, 3).value().changes.size(), 3U);
    EXPECT_EQ(reader.poll(*db, 3).value().changes.size(), 2U);
}

/// Checks that a change that commits after a newer one is still read: the reader keeps the gap.
TEST(Changes, LateCommitFillsGap) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    auto log = ChangeLog::open(*db, "air");
    ASSERT_TRUE(log.ok());
    ASSERT_TRUE(log.value().record("library", "track", 1, ChangeType::insert).ok());
    // Make a gap by hand: ID 3 is there, ID 2 comes later (as a transaction that commits late).
    ASSERT_TRUE(db->run("INSERT INTO dc_change (id, module, entity, entity_id, change_type, changed_at_ms, origin) "
                        "VALUES (3, 'library', 'track', 3, 1, 0, 'x')")
                    .ok());
    ChangeReader reader;
    auto first = reader.poll(*db);
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(first.value().changes.size(), 2U);
    EXPECT_EQ(reader.pending_gaps(), 1U);
    ASSERT_TRUE(db->run("INSERT INTO dc_change (id, module, entity, entity_id, change_type, changed_at_ms, origin) "
                        "VALUES (2, 'library', 'track', 2, 1, 0, 'x')")
                    .ok());
    auto second = reader.poll(*db);
    ASSERT_TRUE(second.ok());
    ASSERT_EQ(second.value().changes.size(), 1U);
    EXPECT_EQ(second.value().changes[0].id, 2);
    EXPECT_EQ(reader.pending_gaps(), 0U);
}

/// Checks that a gap is forgotten after the timeout: a transaction that rolled back.
TEST(Changes, GapTimesOut) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    ASSERT_TRUE(dc::db::install_change_log(*db).ok());
    ASSERT_TRUE(db->run("INSERT INTO dc_change (id, module, entity, entity_id, change_type, changed_at_ms, origin) "
                        "VALUES (1, 'a', 'b', 1, 1, 0, ''), (4, 'a', 'b', 4, 1, 0, '')")
                    .ok());
    ChangeReader reader(0, std::chrono::milliseconds(0));
    ASSERT_TRUE(reader.poll(*db).ok());
    EXPECT_EQ(reader.pending_gaps(), 0U);
}

/// Checks that prune() removes old changes, and that a reader that is behind gets reload.
TEST(Changes, PruneAndReload) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    auto log = ChangeLog::open(*db, "vox");
    ASSERT_TRUE(log.ok());
    ChangeReader behind;
    for (int i = 1; i <= 3; ++i) {
        ASSERT_TRUE(log.value().record("library", "track", i, ChangeType::update).ok());
    }
    ChangeReader current(dc::db::latest_change_id(*db).value());
    auto removed = log.value().prune(std::numeric_limits<s64>::max());
    ASSERT_TRUE(removed.ok()) << removed.error().message;
    EXPECT_EQ(removed.value(), 3);
    ASSERT_TRUE(log.value().record("library", "track", 9, ChangeType::update).ok());

    auto late = behind.poll(*db);
    ASSERT_TRUE(late.ok());
    EXPECT_TRUE(late.value().reload);
    auto fine = current.poll(*db);
    ASSERT_TRUE(fine.ok());
    EXPECT_FALSE(fine.value().reload);
    ASSERT_EQ(fine.value().changes.size(), 2U);  // The prune mark and the new change.
    EXPECT_EQ(fine.value().changes[1].entity_id, 9);
    EXPECT_EQ(log.value().prune(0).value(), 0);
}

/// Checks that a change in a transaction that rolls back is not in the log.
TEST(Changes, RollbackRemovesChange) {
    auto db = open_memory();
    ASSERT_TRUE(db);
    auto log = ChangeLog::open(*db, "floor");
    ASSERT_TRUE(log.ok());
    {
        auto t = dc::db::Transaction::begin(*db);
        ASSERT_TRUE(t.ok());
        ASSERT_TRUE(log.value().record("library", "track", 1, ChangeType::remove).ok());
    }
    EXPECT_EQ(dc::db::latest_change_id(*db).value(), 0);
}

}  // namespace
