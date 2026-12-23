// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/change_tracked.hpp>

#include <utility>

namespace dc::db {

/// Changes the schema first, because the change log needs only its own table.
Result<ChangeTracked::Opened> ChangeTracked::open_tracked(std::unique_ptr<Connection> connection,
                                                          std::string_view module, std::span<const Migration> steps,
                                                          std::string_view origin, LegacyVersion legacy) {
    if (!connection) {
        return Error{ErrorCode::invalid_argument, "The store needs an open connection."};
    }
    if (auto migrated = migrate(*connection, module, steps, legacy); !migrated) {
        return migrated.error();
    }
    auto log = ChangeLog::open(*connection, origin);
    if (!log) {
        return log.error();
    }
    auto changes = std::make_unique<ChangeLog>(std::move(log).value());
    return Opened{std::move(connection), std::move(changes)};
}

/// Moves the parts in.
ChangeTracked::ChangeTracked(Opened opened, std::string_view module) noexcept
    : db_(std::move(opened.connection)), changes_(std::move(opened.changes)), module_(module) {}

/// The member order closes the log before the connection.
ChangeTracked::~ChangeTracked() = default;

/// Adds the module to the change.
Result<void> ChangeTracked::changed(std::string_view entity, s64 id, ChangeType type) {
    return changes_->record(module_, entity, id, type);
}

/// Uses a Batch, so that it also runs in a transaction of the caller.
Result<void> ChangeTracked::logged_one(std::string_view sql, std::initializer_list<Value> values, const char* not_found,
                                       std::string_view entity, s64 id, ChangeType type) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = run_one(*db_, sql, values, not_found); !ran) {
        return ran;
    }
    if (auto logged = changed(entity, id, type); !logged) {
        return logged;
    }
    return batch.value().commit();
}

}  // namespace dc::db
