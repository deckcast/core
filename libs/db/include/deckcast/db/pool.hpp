// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A pool of connections to one database, for programs that use the database from more than one thread.

#include <deckcast/base/result.hpp>
#include <deckcast/db/connection.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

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
    class Lease {
    public:
        /// Gives the connection back.
        ~Lease();

        /// Moves the lease. The source becomes empty.
        Lease(Lease&& other) noexcept;

        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        Lease& operator=(Lease&&) = delete;

        /// Gives the connection.
        [[nodiscard]] Connection& operator*() const noexcept { return *connection_; }

        /// Gives the connection.
        [[nodiscard]] Connection* operator->() const noexcept { return connection_.get(); }

    private:
        friend class ConnectionPool;

        /// Takes a connection from the pool.
        Lease(ConnectionPool& pool, std::unique_ptr<Connection> connection) noexcept;

        ConnectionPool* pool_;
        std::unique_ptr<Connection> connection_;
    };

    /// Makes a pool and opens the first connection, so that a wrong configuration fails here.
    [[nodiscard]] static Result<std::unique_ptr<ConnectionPool>> create(const Config& config,
                                                                        std::size_t max_connections);

    /// Closes the idle connections. Destroy all the leases first.
    ~ConnectionPool();

    ConnectionPool(const ConnectionPool&) = delete;
    ConnectionPool& operator=(const ConnectionPool&) = delete;

    /// Lends a connection. When all connections are in use, waits until one comes back or the timeout
    /// ends. A timeout gives ErrorCode::conflict.
    [[nodiscard]] Result<Lease> acquire(std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// Gives the maximum number of connections.
    [[nodiscard]] std::size_t max_connections() const noexcept { return max_; }

    /// Gives the number of open connections, lent or idle.
    [[nodiscard]] std::size_t open_connections() const;

private:
    /// Keeps the settings. Use create().
    ConnectionPool(Config config, std::size_t max_connections);

    /// Takes back a connection from a Lease.
    void release(std::unique_ptr<Connection> connection) noexcept;

    Config config_;
    std::size_t max_;
    mutable std::mutex mutex_;
    std::condition_variable returned_;
    std::vector<std::unique_ptr<Connection>> idle_;
    std::size_t open_{0};
};

}  // namespace dc::db
