// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A pool of objects that one thread at a time can use, for example database connections.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace dc {

/// Keeps open objects and lends them to threads. A thread takes a Lease, uses the object and destroys the lease, which
/// gives the object back. The pool opens objects when they are necessary, up to the maximum.
///
/// Destroy all the leases before the pool. Do not use it on the audio thread: it locks a mutex.
template <class T>
class ObjectPool {
public:
    /// What a pool needs to know about its objects.
    struct Options {
        std::function<Result<std::unique_ptr<T>>()> open;  ///< Opens one object. More than one thread can call it.
        std::function<void(T&)> on_return;                 ///< Cleans an object that comes back. Can be empty.
        std::string busy_message;                          ///< The message of the error after a timeout.
    };

    /// An object that a thread borrowed. The destructor gives it back.
    class Lease {
    public:
        /// Cleans the object and gives it back.
        ~Lease() {
            if (object_) {
                pool_->give_back(std::move(object_));
            }
        }

        /// Moves the lease. The source becomes empty.
        Lease(Lease&& other) noexcept : pool_(other.pool_), object_(std::move(other.object_)) {}

        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        Lease& operator=(Lease&&) = delete;

        /// Gives the object.
        [[nodiscard]] T& operator*() const noexcept { return *object_; }

        /// Gives the object.
        [[nodiscard]] T* operator->() const noexcept { return object_.get(); }

    private:
        friend class ObjectPool;

        /// Takes an object from the pool.
        Lease(ObjectPool& pool, std::unique_ptr<T> object) noexcept : pool_(&pool), object_(std::move(object)) {}

        ObjectPool* pool_;
        std::unique_ptr<T> object_;
    };

    /// Makes a pool and opens the first object, so that a wrong configuration fails here.
    [[nodiscard]] static Result<std::unique_ptr<ObjectPool>> create(Options options, usize max) {
        if (!options.open || max == 0) {
            return fail(ErrorCode::invalid_argument, "A pool needs a function that opens, and at least one object.");
        }
        std::unique_ptr<ObjectPool> pool(new ObjectPool(std::move(options), max));
        auto first = pool->options_.open();
        if (!first) {
            return first.error();
        }
        pool->idle_.push_back(std::move(first).value());
        pool->open_ = 1;
        return pool;
    }

    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;

    /// Lends an object. When all the objects are in use, waits until one comes back or the timeout ends. A timeout
    /// gives ErrorCode::conflict.
    [[nodiscard]] Result<Lease> acquire(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        if (!returned_.wait_for(lock, timeout, [this] { return !idle_.empty() || open_ < max_; })) {
            return fail(ErrorCode::conflict, options_.busy_message);
        }
        if (!idle_.empty()) {
            auto object = std::move(idle_.back());
            idle_.pop_back();
            return Lease(*this, std::move(object));
        }
        // Open outside the lock, because opening can take time. Count the object first, so that other threads do not
        // open too many.
        ++open_;
        lock.unlock();
        auto opened = options_.open();
        if (!opened) {
            lock.lock();
            --open_;
            lock.unlock();
            returned_.notify_one();
            return opened.error();
        }
        return Lease(*this, std::move(opened).value());
    }

    /// Gives the maximum number of objects.
    [[nodiscard]] usize max() const noexcept { return max_; }

    /// Gives the number of open objects, lent or idle.
    [[nodiscard]] usize open_count() const {
        const std::lock_guard lock(mutex_);
        return open_;
    }

private:
    /// Reserves the idle list, so that give_back() does not allocate. Use create().
    ObjectPool(Options options, usize max) : options_(std::move(options)), max_(max) { idle_.reserve(max_); }

    /// Cleans an object, puts it in the idle list and wakes one waiting thread.
    void give_back(std::unique_ptr<T> object) noexcept {
        if (options_.on_return) {
            options_.on_return(*object);
        }
        {
            const std::lock_guard lock(mutex_);
            idle_.push_back(std::move(object));
        }
        returned_.notify_one();
    }

    Options options_;
    usize max_;
    mutable std::mutex mutex_;
    std::condition_variable returned_;
    std::vector<std::unique_ptr<T>> idle_;
    usize open_{0};
};

}  // namespace dc
