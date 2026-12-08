// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The link between a Window and the accessibility adapter of the system. The adapter can call it from any thread:
/// on Linux, AT-SPI calls come from a thread of AccessKit. The window reads it on the UI thread.

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/ui/access.hpp>

namespace dc::ui::detail {

/// The state that the accessibility adapter and the window share.
class AccessChannel {
public:
    /// Makes a channel. wake must be safe to call from any thread: it wakes the event loop of the window.
    explicit AccessChannel(std::function<void()> wake) : wake_(std::move(wake)) {}

    /// A screen reader started to read the window. The window sends the full tree on its next frame.
    void activate() {
        need_full_.store(true, std::memory_order_release);
        active_.store(true, std::memory_order_release);
        if (wake_) {
            wake_();
        }
    }

    /// No screen reader reads the window now. The window stops making tree updates.
    void deactivate() noexcept { active_.store(false, std::memory_order_release); }

    /// Adds a request from assistive technology and wakes the window, which does it on the UI thread.
    void request(const AccessRequest& request) {
        {
            std::lock_guard lock(mutex_);
            requests_.push_back(request);
        }
        if (wake_) {
            wake_();
        }
    }

    /// Tells if a screen reader reads the window.
    [[nodiscard]] bool active() const noexcept { return active_.load(std::memory_order_acquire); }

    /// Gives true one time after each activation: the window must send the full tree.
    [[nodiscard]] bool take_full() noexcept { return need_full_.exchange(false, std::memory_order_acq_rel); }

    /// Removes and gives the requests, in the order in which they came.
    [[nodiscard]] std::vector<AccessRequest> take_requests() {
        std::lock_guard lock(mutex_);
        return std::exchange(requests_, {});
    }

    /// Sets the window title, which is the name of the window node.
    void set_title(std::string title) {
        std::lock_guard lock(mutex_);
        title_ = std::move(title);
    }

    /// Gives the window title.
    [[nodiscard]] std::string title() const {
        std::lock_guard lock(mutex_);
        return title_;
    }

private:
    std::function<void()> wake_;
    mutable std::mutex mutex_;
    std::vector<AccessRequest> requests_;
    std::string title_;
    std::atomic<bool> active_{false};
    std::atomic<bool> need_full_{false};
};

}  // namespace dc::ui::detail
