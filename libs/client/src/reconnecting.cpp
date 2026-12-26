// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/reconnecting.hpp>

#include <algorithm>
#include <random>

namespace dc::client {

/// Takes a different start number for each object.
RetryTimer::RetryTimer(RetryWaits waits) : waits_(waits), step_(waits.first), random_(std::random_device{}() | 1U) {}

/// Uses a xorshift generator. The numbers do not need to be secret.
std::chrono::milliseconds RetryTimer::next() {
    random_ ^= random_ << 13U;
    random_ ^= random_ >> 17U;
    random_ ^= random_ << 5U;
    const auto half = step_ / 2;
    const auto wait = half + std::chrono::milliseconds(random_ % static_cast<u32>(half.count() + 1));
    step_ = (std::min)(step_ * 2, waits_.longest);
    return wait;
}

/// Makes the thread one time.
void Reconnecting::start_connection() {
    if (!thread_.joinable()) {
        stopping_ = false;
        thread_ = std::thread([this] { run(); });
    }
}

/// Wakes a thread that waits for the next try.
void Reconnecting::stop_connection() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

/// Waits between the tries on the condition, so that a stop does not wait.
void Reconnecting::run() {
    while (!stopping_) {
        if (run_connection()) {
            timer_.reset();
        }
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, timer_.next(), [this] { return stopping_.load(); });
    }
}

}  // namespace dc::client
