// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The SQL dialect of each back end: the SQL text and the rules that are different on SQLite, MySQL, PostgreSQL,
/// SQL Server and Firebird. The archive, the migrations and the change log ask the dialect, so that they have no
/// switch on the back end. A new back end adds one Dialect class. Internal to dc_db.
///
/// The dialects are in all builds, also when the build has no client library of the back end: an archive or a
/// profile names a back end that this build cannot open.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::db::detail {

/// When the archive import sets the identity counters to the highest ID.
enum class IdentityReset : u8 {
    none,            ///< The back end moves the counter when it inserts a higher ID (SQLite, MySQL).
    in_transaction,  ///< In the transaction of the rows (PostgreSQL sequences, SQL Server).
    after_commit,    ///< With DDL after the rows are committed (Firebird).
};

/// The SQL rules of one back end. The objects have no state: dialect_of() gives one object for each back end.
class Dialect {
public:
    /// Releases the dialect.
    virtual ~Dialect();

    /// Gives the back end.
    [[nodiscard]] virtual Backend backend() const noexcept = 0;
    /// Gives the key of the back end in profiles and archive manifests, for example "sqlite". The text ends with a
    /// null character.
    [[nodiscard]] virtual std::string_view key() const noexcept = 0;
    /// Gives the name of the back end for people, for example "SQLite". The text ends with a null character.
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    /// Gives a table or column name as a quoted identifier. The default uses double quotes.
    [[nodiscard]] virtual std::string quote(std::string_view identifier) const;

    /// Gives the clause that limits a query to "?" rows. It comes after ORDER BY. The default is " LIMIT ?".
    [[nodiscard]] virtual std::string_view limit_clause() const noexcept;

    /// Gives the SQL that makes a table when it does not exist. The table name is plain (a to z, 0 to 9, "_") and
    /// the columns have no single quote. The default is CREATE TABLE IF NOT EXISTS.
    [[nodiscard]] virtual std::string create_table_if_missing(std::string_view table, std::string_view columns) const;

    /// Gives the SQL that counts the user tables with a name. The name is a parameter in lower case.
    [[nodiscard]] virtual std::string_view table_count_sql() const noexcept = 0;

    /// Gives the SQL that lists the names of the user tables, also the version tables.
    [[nodiscard]] virtual std::string_view user_tables_sql() const noexcept = 0;

    /// Gives the SQL that lists the foreign keys of the database as (table, referenced table) rows, or an empty
    /// text when the back end asks each table (see table_foreign_keys_sql()).
    [[nodiscard]] virtual std::string_view foreign_keys_sql() const noexcept = 0;

    /// Gives the SQL that lists the referenced tables of the table in parameter 1, or an empty text when
    /// foreign_keys_sql() lists all keys. The default is empty.
    [[nodiscard]] virtual std::string_view table_foreign_keys_sql() const noexcept;

    /// Gives the SQL that lists the identity columns as (table, column) rows, or an empty text when the back end
    /// moves the counter by itself. The default is empty.
    [[nodiscard]] virtual std::string_view identity_columns_sql() const noexcept;

    /// Gives the SQL that lets an insert set the value of an identity column of a table, or stops it again. An
    /// empty text when the back end does not need it. The default is empty.
    [[nodiscard]] virtual std::string identity_insert_sql(std::string_view table, bool on) const;

    /// Tells when the archive import sets the identity counters. The default is IdentityReset::none.
    [[nodiscard]] virtual IdentityReset identity_reset() const noexcept;

    /// Sets the identity counter of a column, so that the next ID is next. The default does nothing.
    [[nodiscard]] virtual Result<void> reset_identity(Connection& connection, std::string_view table,
                                                      std::string_view column, s64 next) const;

    /// Tells if each DDL statement commits the transaction (MySQL). Then a migration runs its SQL before it changes
    /// the version row, and takes a named lock. The default is false.
    [[nodiscard]] virtual bool ddl_commits() const noexcept;

protected:
    /// Makes a dialect.
    Dialect() = default;
    Dialect(const Dialect&) = delete;
    Dialect& operator=(const Dialect&) = delete;
};

/// Gives the dialect of a back end.
[[nodiscard]] const Dialect& dialect_of(Backend backend) noexcept;

/// Gives the back end of a key of Dialect::key(), or no back end for an unknown key.
[[nodiscard]] std::optional<Backend> backend_of_key(std::string_view key) noexcept;

}  // namespace dc::db::detail
