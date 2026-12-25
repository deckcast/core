// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts that are the same for all the stores of the library.

#include "schema.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/read_rows.hpp>

#include <memory>
#include <span>
#include <string_view>
#include <utility>

namespace dc::broadcast::detail {

/// Opens a connection and gives it to the open() function of a store.
template <class Store>
[[nodiscard]] Result<std::unique_ptr<Store>> open_store(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return Store::open(std::move(connection).value(), origin);
}

/// Gives the schema for a connection. A null connection has no schema, and then the store gives the error.
[[nodiscard]] inline std::span<const db::Migration> schema_for(const std::unique_ptr<db::Connection>& connection) {
    return connection ? schema_of(connection->backend()) : std::span<const db::Migration>{};
}

/// Reads the first column, for example a key.
[[nodiscard]] inline s64 read_key(const db::Statement& s) {
    return s.column_int(0);
}

/// Gives ErrorCode::not_found when the channel does not exist. The error of a foreign key is different on each back
/// end.
[[nodiscard]] inline Result<void> require_channel(db::Connection& db, ChannelId channel) {
    const auto known = db::read_row<s64>(db, "SELECT id FROM broadcast_channel ", "WHERE id = ?", {channel}, read_key,
                                         "The channel does not exist.");
    return known ? Result<void>() : known.error();
}

}  // namespace dc::broadcast::detail
