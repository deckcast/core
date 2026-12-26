// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "dialect.hpp"

#include <gtest/gtest.h>

#include <array>

namespace {

using dc::db::Backend;
using dc::db::detail::dialect_of;
using dc::db::detail::IdentityReset;

constexpr std::array<Backend, 5> kBackends{Backend::sqlite, Backend::mysql, Backend::postgresql, Backend::sqlserver,
                                           Backend::firebird};

/// Dialect: each back end has its own dialect and key.
TEST(Dialect, EachBackEndHasItsOwnDialectAndKey) {
    for (const auto backend : kBackends) {
        const auto& dialect = dialect_of(backend);
        EXPECT_EQ(dialect.backend(), backend);
        EXPECT_EQ(dc::db::detail::backend_of_key(dialect.key()), backend);
        EXPECT_FALSE(dialect.name().empty());
        EXPECT_FALSE(dialect.table_count_sql().empty());
        EXPECT_FALSE(dialect.user_tables_sql().empty());
    }
    EXPECT_FALSE(dc::db::detail::backend_of_key("oracle").has_value());
}

/// Dialect: quotes names as the back end needs.
TEST(Dialect, QuotesNamesAsTheBackEndNeeds) {
    EXPECT_EQ(dialect_of(Backend::sqlite).quote("track"), "\"track\"");
    EXPECT_EQ(dialect_of(Backend::postgresql).quote("track"), "\"track\"");
    EXPECT_EQ(dialect_of(Backend::mysql).quote("track"), "`track`");
    EXPECT_EQ(dialect_of(Backend::sqlserver).quote("track"), "[track]");
    EXPECT_EQ(dialect_of(Backend::firebird).quote("track"), "\"TRACK\"");
}

/// Dialect: limits rows with limit or fetch.
TEST(Dialect, LimitsRowsWithLimitOrFetch) {
    EXPECT_EQ(dialect_of(Backend::sqlite).limit_clause(), " LIMIT ?");
    EXPECT_EQ(dialect_of(Backend::mysql).limit_clause(), " LIMIT ?");
    EXPECT_EQ(dialect_of(Backend::postgresql).limit_clause(), " LIMIT ?");
    EXPECT_EQ(dialect_of(Backend::sqlserver).limit_clause(), " OFFSET 0 ROWS FETCH NEXT ? ROWS ONLY");
    EXPECT_EQ(dialect_of(Backend::firebird).limit_clause(), " OFFSET 0 ROWS FETCH NEXT ? ROWS ONLY");
}

/// Dialect: locks a row in the way of the back end.
TEST(Dialect, LocksARow) {
    EXPECT_EQ(dialect_of(Backend::sqlite).lock_row_sql("night"), "SELECT id FROM night WHERE id = ?");
    EXPECT_EQ(dialect_of(Backend::mysql).lock_row_sql("night"), "SELECT id FROM night WHERE id = ? FOR UPDATE");
    EXPECT_EQ(dialect_of(Backend::postgresql).lock_row_sql("night"), "SELECT id FROM night WHERE id = ? FOR UPDATE");
    EXPECT_EQ(dialect_of(Backend::sqlserver).lock_row_sql("night"),
              "SELECT id FROM night WITH (UPDLOCK, ROWLOCK) WHERE id = ?");
    EXPECT_EQ(dialect_of(Backend::firebird).lock_row_sql("night"), "SELECT id FROM night WHERE id = ? WITH LOCK");
}

/// Dialect: makes a table only when it is missing.
TEST(Dialect, MakesATableOnlyWhenItIsMissing) {
    EXPECT_EQ(dialect_of(Backend::sqlite).create_table_if_missing("dc_schema_version", "version INTEGER NOT NULL"),
              "CREATE TABLE IF NOT EXISTS dc_schema_version (version INTEGER NOT NULL)");
    EXPECT_EQ(dialect_of(Backend::sqlserver).create_table_if_missing("dc_schema_version", "version INTEGER NOT NULL"),
              "IF OBJECT_ID(N'dc_schema_version', N'U') IS NULL "
              "CREATE TABLE dc_schema_version (version INTEGER NOT NULL)");
    EXPECT_EQ(dialect_of(Backend::firebird).create_table_if_missing("dc_schema_version", "version INTEGER NOT NULL"),
              "EXECUTE BLOCK AS BEGIN "
              "IF (NOT EXISTS (SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = 'DC_SCHEMA_VERSION')) THEN "
              "EXECUTE STATEMENT 'CREATE TABLE dc_schema_version (version INTEGER NOT NULL)'; END");
}

/// Dialect: knows the identity rules of the back end.
TEST(Dialect, KnowsTheIdentityRulesOfTheBackEnd) {
    EXPECT_EQ(dialect_of(Backend::sqlite).identity_reset(), IdentityReset::none);
    EXPECT_EQ(dialect_of(Backend::mysql).identity_reset(), IdentityReset::none);
    EXPECT_EQ(dialect_of(Backend::postgresql).identity_reset(), IdentityReset::in_transaction);
    EXPECT_EQ(dialect_of(Backend::firebird).identity_reset(), IdentityReset::after_commit);
    EXPECT_EQ(dialect_of(Backend::sqlserver).identity_insert_sql("track", true), "SET IDENTITY_INSERT [track] ON");
    EXPECT_TRUE(dialect_of(Backend::sqlite).identity_insert_sql("track", true).empty());
    EXPECT_TRUE(dialect_of(Backend::sqlite).identity_columns_sql().empty());
    EXPECT_TRUE(dialect_of(Backend::mysql).ddl_commits());
    EXPECT_FALSE(dialect_of(Backend::postgresql).ddl_commits());
}

/// Dialect: sqlite lists foreign keys for each table.
TEST(Dialect, SqliteListsForeignKeysForEachTable) {
    EXPECT_TRUE(dialect_of(Backend::sqlite).foreign_keys_sql().empty());
    EXPECT_FALSE(dialect_of(Backend::sqlite).table_foreign_keys_sql().empty());
    EXPECT_FALSE(dialect_of(Backend::postgresql).foreign_keys_sql().empty());
    EXPECT_TRUE(dialect_of(Backend::postgresql).table_foreign_keys_sql().empty());
}

}  // namespace
