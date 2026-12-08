// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Schema migrations: numbered SQL scripts that change a database from one schema version to the next.
/// The version is in the table dc_schema_version, so the same code works on all back ends. Each back
/// end has its own scripts, because the SQL dialects are different.

#include <deckcast/base/result.hpp>
#include <deckcast/db/connection.hpp>

#include <span>
#include <string_view>

namespace dc::db {

/// One step of a schema.
struct Migration {
    int version;                   ///< The schema version after this step: 1, 2, 3 and so on.
    std::string_view description;  ///< What the step changes, for the log.
    std::string_view sql;          ///< The SQL statements of the step. Empty only sets the version.
};

/// Gives the schema version of the database. A database with no dc_schema_version table gives 0.
[[nodiscard]] Result<int> schema_version(Connection& connection);

/// Runs the steps that the database does not have yet, in order. Each step runs in its own
/// transaction with the update of the version, so a failed step changes nothing.
///
/// The versions must start at 1 and increase by 1. When the database has a version that is higher
/// than the last step, the function gives ErrorCode::unsupported: a newer program made the database.
/// Gives the schema version after the migration.
[[nodiscard]] Result<int> migrate(Connection& connection, std::span<const Migration> steps);

}  // namespace dc::db
