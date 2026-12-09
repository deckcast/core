// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Schema migrations: numbered SQL scripts that change a database from one schema version to the next.
/// Each back end has its own scripts, because the SQL dialects are different.
///
/// One database can hold the tables of many modules, for example the music library and the tables of
/// each DeckCast program. Each module has its own version, in the table dc_module_version. Thus a new
/// version of one program does not change the version of the tables of a different program.
/// The older functions without a module use the table dc_schema_version, with one version.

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

/// The name of the module that owns the version table of the older functions without a module.
/// migrate() with this module and LegacyVersion::adopt starts from the version in dc_schema_version.
inline constexpr std::string_view legacy_module = "library";

/// What a module migration does when the module has no version yet.
enum class LegacyVersion {
    ignore,  ///< Start at version 0.
    adopt,   ///< Start at the version in dc_schema_version, when that table exists. For dc_library.
};

/// Tells if a module name is valid: 1 to 100 characters of a to z, 0 to 9, ".", "_" and "-".
/// Use the name of the program or library, for example "library", "air" or "floor.cues".
[[nodiscard]] bool is_valid_module(std::string_view module) noexcept;

/// Gives the schema version of a module. A module with no version gives 0.
[[nodiscard]] Result<int> schema_version(Connection& connection, std::string_view module);

/// Runs the steps of a module that the database does not have yet, in order. Each step runs in its
/// own transaction with the update of the version of the module, so a failed step changes nothing.
///
/// Many programs can migrate the same database at the same time: the version update locks the row of
/// the module, and a program that finds the step done by a different program continues with the next
/// step. On MySQL and MariaDB a DDL statement ends the transaction, so the steps must be safe to run
/// again.
///
/// The versions must start at 1 and increase by 1. An invalid module name gives
/// ErrorCode::invalid_argument. A database with a version that is higher than the last step gives
/// ErrorCode::unsupported. Gives the schema version of the module after the migration.
[[nodiscard]] Result<int> migrate(Connection& connection, std::string_view module, std::span<const Migration> steps,
                                  LegacyVersion legacy = LegacyVersion::ignore);

}  // namespace dc::db
