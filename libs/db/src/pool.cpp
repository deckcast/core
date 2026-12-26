// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/pool.hpp>

#include <deckcast/base/types.hpp>

#include <utility>

namespace dc::db {

/// Opens the first connection to check the settings. A SQLite database in memory has a maximum of 1.
Result<std::unique_ptr<ConnectionPool>> ConnectionPool::create(const Config& config, usize max_connections) {
    if (max_connections > 1 && config.backend == Backend::sqlite && config.file.empty()) {
        max_connections = 1;
    }
    ObjectPool<Connection>::Options options;
    options.open = [config] { return Connection::open(config); };
    options.on_return = [](Connection& connection) {
        if (connection.in_transaction()) {
            (void)connection.rollback();
        }
    };
    options.busy_message = "No database connection became free before the timeout.";
    auto pool = ObjectPool<Connection>::create(std::move(options), max_connections);
    if (!pool) {
        return pool.error();
    }
    return std::unique_ptr<ConnectionPool>(new ConnectionPool(std::move(pool).value()));
}

/// Waits in the pool of the connections.
Result<ConnectionPool::Lease> ConnectionPool::acquire(std::chrono::milliseconds timeout) {
    return pool_->acquire(timeout);
}

}  // namespace dc::db
