// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of a store that records its changes. A store holds the tables of one module, for example the music
/// library or the night plan. Each store owns its connection and its change log, and writes each change of a row in
/// the same transaction as the row.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <initializer_list>
#include <memory>
#include <span>
#include <string_view>

namespace dc::db {

/// Gives a store its connection, its change log and the functions that record a change. Derive the store from it, and
/// put the prepared statements of the store in the derived class, so that they are destroyed before the connection.
/// For one thread at a time.
class ChangeTracked {
public:
    ChangeTracked(const ChangeTracked&) = delete;
    ChangeTracked& operator=(const ChangeTracked&) = delete;

    /// Gives the database connection, for example for a transaction around many changes.
    [[nodiscard]] Connection& connection() noexcept { return *db_; }

protected:
    /// An open connection with the schema of the module, and its change log.
    struct Opened {
        std::unique_ptr<Connection> connection;  ///< The connection.
        std::unique_ptr<ChangeLog> changes;      ///< The log. After the connection, so that it is destroyed first.
    };

    /// Runs the migration steps of the module and opens the change log. The origin names the program in each change,
    /// for example "floor". An empty connection gives ErrorCode::invalid_argument.
    [[nodiscard]] static Result<Opened> open_tracked(std::unique_ptr<Connection> connection, std::string_view module,
                                                     std::span<const Migration> steps, std::string_view origin,
                                                     LegacyVersion legacy = LegacyVersion::ignore);

    /// Takes the result of open_tracked(). The module name must be a constant, because the store keeps the view.
    ChangeTracked(Opened opened, std::string_view module) noexcept;

    /// Closes the change log, then the connection. A store is not destroyed through this class.
    ~ChangeTracked();

    /// Records a change of a row of the module. Call it in the transaction of the change of the row.
    [[nodiscard]] Result<void> changed(std::string_view entity, s64 id, ChangeType type);

    /// Runs a statement that must change one row, and records the change, in one transaction. When the statement
    /// changes no row, gives ErrorCode::not_found with the message.
    [[nodiscard]] Result<void> logged_one(std::string_view sql, std::initializer_list<Value> values,
                                          const char* not_found, std::string_view entity, s64 id, ChangeType type);

    std::unique_ptr<Connection> db_;      ///< The connection of the store.
    std::unique_ptr<ChangeLog> changes_;  ///< The log. After db_, so that it is destroyed first.

private:
    std::string_view module_;
};

}  // namespace dc::db
