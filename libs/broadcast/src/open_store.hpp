// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The start that is the same for all the stores of the library.

#include "schema.hpp"

#include <deckcast/base/result.hpp>
#include <deckcast/db/connection.hpp>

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

}  // namespace dc::broadcast::detail
