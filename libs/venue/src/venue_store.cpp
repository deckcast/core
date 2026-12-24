// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/venue_store.hpp>

#include "schema.hpp"

#include <span>

namespace dc::venue {

/// An empty connection gives the error of open_tracked().
Result<VenueStore::Opened> VenueStore::open_venue(std::unique_ptr<db::Connection> connection, std::string_view origin) {
    const auto steps = connection ? detail::schema_of(connection->backend()) : std::span<const db::Migration>{};
    return open_tracked(std::move(connection), module, steps, origin);
}

/// Uses the entity of the store.
Result<void> VenueStore::night_changed(NightId night, db::ChangeType type) {
    return changed(entity_, night, type);
}

/// Uses the entity of the store.
Result<void> VenueStore::change_row(NightId night, std::string_view sql, std::initializer_list<db::Value> values,
                                    const char* not_found) {
    return logged_one(sql, values, not_found, entity_, night, db::ChangeType::update);
}

/// Locks the night first, so that all back ends give the same error for a missing night. It reads the new ID before it
/// writes the change log, because the log is an INSERT too.
Result<s64> VenueStore::insert_row(NightId night, std::string_view sql, std::initializer_list<db::Value> values) {
    auto batch = db::Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (night != 0) {
        if (auto locked = lock_night(night); !locked) {
            return locked.error();
        }
    }
    if (auto ran = db_->run(sql, values); !ran) {
        return ran.error();
    }
    const s64 id = db_->last_insert_id();
    if (auto logged = night != 0 ? night_changed(night) : night_changed(id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// An UPDATE that keeps the value locks the row on all back ends. SELECT ... FOR UPDATE is not in SQLite or SQL Server.
Result<void> VenueStore::lock_night(NightId night) {
    return db::run_one(*db_, "UPDATE venue_night SET starts_ms = starts_ms WHERE id = ?", {night},
                       "The night does not exist.");
}

/// The transaction of the caller already gives one state.
Result<std::optional<db::Transaction>> VenueStore::begin_snapshot() {
    if (db_->in_transaction()) {
        return std::optional<db::Transaction>{};
    }
    auto begun = db::Transaction::begin_read(*db_);
    if (!begun) {
        return begun.error();
    }
    return std::optional<db::Transaction>(std::move(begun).value());
}

}  // namespace dc::venue
