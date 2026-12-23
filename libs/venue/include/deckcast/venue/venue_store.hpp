// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base classes of the stores of dc_venue. All the stores use the tables of the module "venue", and each one
/// records its changes with its own entity and the ID of the night.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/venue/night.hpp>

#include <initializer_list>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace dc::venue {

/// The name of the module in the schema versions and in the change log.
inline constexpr std::string_view module = "venue";

/// The functions that all the stores of dc_venue use to write rows of a night.
class VenueStore : public db::ChangeTracked {
protected:
    /// Takes the open connection. The entity must be a constant, because the store keeps the view.
    VenueStore(Opened opened, std::string_view entity) noexcept
        : ChangeTracked(std::move(opened), module), entity_(entity) {}

    /// Runs the migrations of the module "venue" and opens the change log.
    [[nodiscard]] static Result<Opened> open_venue(std::unique_ptr<db::Connection> connection, std::string_view origin);

    /// Records a change of the entity of this store in a night.
    [[nodiscard]] Result<void> night_changed(NightId night, db::ChangeType type = db::ChangeType::update);

    /// Runs a statement that must change one row, and records the change of the night, in one transaction.
    [[nodiscard]] Result<void> change_row(NightId night, std::string_view sql, std::initializer_list<db::Value> values,
                                          const char* not_found);

    /// Runs an INSERT and records the change of the night, in one transaction. Gives the new ID. A night that does not
    /// exist gives ErrorCode::not_found. Night 0 is for a new night: the function records an insert with the new ID.
    [[nodiscard]] Result<s64> insert_row(NightId night, std::string_view sql, std::initializer_list<db::Value> values);

    /// Locks a night until the end of the transaction. A different program that locks the same night waits. Use it
    /// before a check of more than one row. A night that does not exist gives ErrorCode::not_found.
    [[nodiscard]] Result<void> lock_night(NightId night);

    /// Starts a snapshot, so that many queries read the same state. Gives no transaction when the caller has one.
    [[nodiscard]] Result<std::optional<db::Transaction>> begin_snapshot();

private:
    std::string_view entity_;
};

/// Gives a store its open() functions. Derive the store from OpenVenueStore<Store>, make this class its friend, and
/// give the store a constructor with the parameter Opened.
template <class Store>
class OpenVenueStore : public VenueStore {
public:
    /// Uses a connection that is already open, for example from db::open_profile(). The origin names the program in the
    /// change log, for example "vox".
    [[nodiscard]] static Result<std::unique_ptr<Store>> open(std::unique_ptr<db::Connection> connection,
                                                             std::string_view origin = {}) {
        auto opened = open_venue(std::move(connection), origin);
        if (!opened) {
            return opened.error();
        }
        return std::unique_ptr<Store>(new Store(std::move(opened).value()));
    }

    /// Opens or makes the tables in a database.
    [[nodiscard]] static Result<std::unique_ptr<Store>> open(const db::Config& config, std::string_view origin = {}) {
        auto connection = db::Connection::open(config);
        if (!connection) {
            return connection.error();
        }
        return open(std::move(connection).value(), origin);
    }

protected:
    using VenueStore::VenueStore;
};

}  // namespace dc::venue
