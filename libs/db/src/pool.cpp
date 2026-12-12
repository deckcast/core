// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/pool.hpp>

#include <deckcast/base/types.hpp>

#include <utility>

namespace dc::db {

/// Keeps the pool and the connection.
ConnectionPool::Lease::Lease(ConnectionPool& pool, std::unique_ptr<Connection> connection) noexcept
    : pool_(&pool), connection_(std::move(connection)) {}

/// Takes the connection from the source.
ConnectionPool::Lease::Lease(Lease&& other) noexcept : pool_(other.pool_), connection_(std::move(other.connection_)) {}

/// Rolls back an open transaction and gives the connection back.
ConnectionPool::Lease::~Lease() {
    if (connection_) {
        if (connection_->in_transaction()) {
            (void)connection_->rollback();
        }
        pool_->release(std::move(connection_));
    }
}

/// Keeps the settings and reserves the idle list. A SQLite database in memory has a maximum of 1.
ConnectionPool::ConnectionPool(Config config, usize max_connections)
    : config_(std::move(config)),
      max_(config_.backend == Backend::sqlite && config_.file.empty() ? 1 : max_connections) {
    // release() is noexcept: with this capacity, its push_back() does not allocate.
    idle_.reserve(max_);
}

/// Opens the first connection to check the settings.
Result<std::unique_ptr<ConnectionPool>> ConnectionPool::create(const Config& config, usize max_connections) {
    if (max_connections == 0) {
        return Error{ErrorCode::invalid_argument, "A pool needs at least one connection."};
    }
    std::unique_ptr<ConnectionPool> pool(new ConnectionPool(config, max_connections));
    auto first = Connection::open(config);
    if (!first) {
        return first.error();
    }
    pool->idle_.push_back(std::move(first).value());
    pool->open_ = 1;
    return pool;
}

/// The idle connections close with the vector.
ConnectionPool::~ConnectionPool() = default;

/// Gives an idle connection, or opens a new one below the maximum, or waits.
Result<ConnectionPool::Lease> ConnectionPool::acquire(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    const bool ready = returned_.wait_for(lock, timeout, [this] { return !idle_.empty() || open_ < max_; });
    if (!ready) {
        return Error{ErrorCode::conflict, "No database connection became free before the timeout."};
    }
    if (!idle_.empty()) {
        auto connection = std::move(idle_.back());
        idle_.pop_back();
        return Lease(*this, std::move(connection));
    }
    // Open outside the lock, because opening can take time. Count the connection first, so that
    // other threads do not open too many.
    ++open_;
    lock.unlock();
    auto opened = Connection::open(config_);
    if (!opened) {
        lock.lock();
        --open_;
        lock.unlock();
        returned_.notify_one();
        return opened.error();
    }
    return Lease(*this, std::move(opened).value());
}

/// Gives the count under the lock.
usize ConnectionPool::open_connections() const {
    const std::lock_guard lock(mutex_);
    return open_;
}

/// Puts the connection in the idle list and wakes one waiting thread.
void ConnectionPool::release(std::unique_ptr<Connection> connection) noexcept {
    {
        const std::lock_guard lock(mutex_);
        idle_.push_back(std::move(connection));
    }
    returned_.notify_one();
}

}  // namespace dc::db
