// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/migrate.hpp>

#include <string>

namespace dc::db {

namespace {

/// Gives the SQL that makes the table of the schema version when it does not exist. SQL Server and
/// Firebird do not have CREATE TABLE IF NOT EXISTS.
std::string_view create_version_table(Backend backend) noexcept {
    if (backend == Backend::firebird) {
        return "EXECUTE BLOCK AS BEGIN "
               "IF (NOT EXISTS (SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = 'DC_SCHEMA_VERSION')) THEN "
               "EXECUTE STATEMENT 'CREATE TABLE dc_schema_version (version INTEGER NOT NULL)'; END";
    }
    if (backend == Backend::sqlserver) {
        return "IF OBJECT_ID(N'dc_schema_version', N'U') IS NULL "
               "CREATE TABLE dc_schema_version (version INTEGER NOT NULL)";
    }
    return "CREATE TABLE IF NOT EXISTS dc_schema_version (version INTEGER NOT NULL)";
}

/// Makes the version table and its one row when they do not exist.
Result<void> ensure_version_table(Connection& connection) {
    if (auto made = connection.execute(create_version_table(connection.backend())); !made) {
        return made;
    }
    auto rows = connection.query("SELECT COUNT(*) FROM dc_schema_version");
    if (!rows) {
        return rows.error();
    }
    const auto* count = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
    if (count == nullptr || *count == 0) {
        if (auto inserted = connection.run("INSERT INTO dc_schema_version (version) VALUES (0)"); !inserted) {
            return inserted.error();
        }
    }
    return {};
}

}  // namespace

/// Reads the version from dc_schema_version, or 0 when the table does not exist yet.
Result<int> schema_version(Connection& connection) {
    if (auto made = ensure_version_table(connection); !made) {
        return made.error();
    }
    auto rows = connection.query("SELECT MAX(version) FROM dc_schema_version");
    if (!rows) {
        return rows.error();
    }
    const auto* version = std::get_if<std::int64_t>(&rows.value().rows.at(0).at(0));
    return version != nullptr ? static_cast<int>(*version) : 0;
}

/// Checks the order of the steps, then runs each missing step and its version update in one
/// transaction.
Result<int> migrate(Connection& connection, std::span<const Migration> steps) {
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (steps[i].version != static_cast<int>(i) + 1) {
            return Error{ErrorCode::invalid_argument, "The migration versions must be 1, 2, 3 and so on."};
        }
    }
    auto current = schema_version(connection);
    if (!current) {
        return current;
    }
    int version = current.value();
    const int latest = static_cast<int>(steps.size());
    if (version > latest) {
        return Error{ErrorCode::unsupported, "The database has schema version " + std::to_string(version) +
                                                 ". This program knows versions up to " + std::to_string(latest) +
                                                 ". A newer program made the database."};
    }
    for (const Migration& step : steps.subspan(static_cast<std::size_t>(version))) {
        auto transaction = Transaction::begin(connection);
        if (!transaction) {
            return transaction.error();
        }
        // An empty step only sets the version, for example when another back end needs the step.
        if (auto ran = step.sql.empty() ? Result<void>{} : connection.execute(step.sql); !ran) {
            return Error{ran.error().code, "Migration " + std::to_string(step.version) + " (" +
                                               std::string(step.description) + ") failed. " + ran.error().message};
        }
        if (auto updated = connection.run("UPDATE dc_schema_version SET version = ?", {std::int64_t{step.version}});
            !updated) {
            return updated.error();
        }
        if (auto committed = transaction.value().commit(); !committed) {
            return committed.error();
        }
        version = step.version;
    }
    return version;
}

}  // namespace dc::db
