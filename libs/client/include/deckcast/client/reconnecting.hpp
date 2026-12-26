// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A mixin that keeps a connection open: it connects again after a failure, with longer waits.

#include <deckcast/base/types.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace dc::client {

/// The waits between two tries.
struct RetryWaits {
    std::chrono::milliseconds first{500};      ///< The wait after the first failure. It doubles each time.
    std::chrono::milliseconds longest{15000};  ///< The longest wait.
};

/// Calculates the wait before each try. The waits are different for each object, so that 100 screens do not all connect
/// at the same time after a failure of the network.
class RetryTimer {
public:
    /// Starts with the first wait.
    explicit RetryTimer(RetryWaits waits = {});

    /// Gives the wait before the next try: from half of the current step to all of it. The step then doubles.
    [[nodiscard]] std::chrono::milliseconds next();

    /// Goes back to the first wait, after a connection that worked.
    void reset() noexcept { step_ = waits_.first; }

private:
    RetryWaits waits_;
    std::chrono::milliseconds step_;
    u32 random_;
};

/// A mixin for an object with one connection on its own thread. The object gives run_connection(), and must call
/// stop_connection() in its destructor, before its members are destroyed.
class Reconnecting {
public:
    Reconnecting(const Reconnecting&) = delete;
    Reconnecting& operator=(const Reconnecting&) = delete;

protected:
    /// Makes the mixin with no thread.
    explicit Reconnecting(RetryWaits waits = {}) : timer_(waits) {}

    /// Stops the thread, if the object did not stop it.
    virtual ~Reconnecting() { stop_connection(); }

    /// Starts the thread. It does nothing when the thread runs.
    void start_connection();

    /// Asks the connection to stop and waits for the thread. start_connection() can start it again.
    void stop_connection();

    /// Tells if the connection must stop. run_connection() asks it often.
    [[nodiscard]] bool stopping() const noexcept { return stopping_; }

    /// Connects and works until the connection ends. Gives true when the connection worked, so that the next wait is
    /// short. It runs on the thread of the connection.
    [[nodiscard]] virtual bool run_connection() = 0;

private:
    /// Runs the connection again and again.
    void run();

    RetryTimer timer_;
    std::atomic<bool> stopping_{false};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
};

}  // namespace dc::client
