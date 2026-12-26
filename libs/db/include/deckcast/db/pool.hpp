// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A pool of connections to one database, for programs that use the database from more than one thread.

#include <deckcast/base/object_pool.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>

#include <chrono>
#include <cstddef>
#include <memory>
#include <utility>

namespace dc::db {

/// Keeps open connections and lends them to threads. A thread takes a Lease, uses the connection and
/// destroys the Lease, which gives the connection back.
///
/// The pool opens connections when they are necessary, up to the maximum. A SQLite database in memory
/// is private to one connection, so its maximum is always 1.
class ConnectionPool {
public:
    /// A connection that a thread borrowed. The destructor gives it back to the pool.
    /// When a transaction is still open, the destructor rolls it back first.
    using Lease = ObjectPool<Connection>::Lease;

    /// Makes a pool and opens the first connection, so that a wrong configuration fails here.
    [[nodiscard]] static Result<std::unique_ptr<ConnectionPool>> create(const Config& config, usize max_connections);

    /// Lends a connection. When all connections are in use, waits until one comes back or the timeout
    /// ends. A timeout gives ErrorCode::conflict.
    [[nodiscard]] Result<Lease> acquire(std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// Gives the maximum number of connections.
    [[nodiscard]] usize max_connections() const noexcept { return pool_->max(); }

    /// Gives the number of open connections, lent or idle.
    [[nodiscard]] usize open_connections() const { return pool_->open_count(); }

private:
    /// Keeps the pool of the connections. Use create().
    explicit ConnectionPool(std::unique_ptr<ObjectPool<Connection>> pool) noexcept : pool_(std::move(pool)) {}

    std::unique_ptr<ObjectPool<Connection>> pool_;
};

}  // namespace dc::db
