// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/live_link.hpp>

#include <deckcast/base/clock.hpp>
#include <deckcast/net/websocket.hpp>

#include <utility>

#include "address.hpp"

namespace dc::client {

namespace {

/// The most messages that wait for the connection.
constexpr usize max_outgoing = 256;

/// How long the thread waits for the server before it looks at its own messages.
constexpr u32 step_ms = 10;

/// The first comparisons come fast, so that the clock is correct soon.
constexpr int fast_clocks = 8;
constexpr s64 fast_clock_ns = 50'000'000;

/// Gives a time in ns.
s64 to_ns(std::chrono::milliseconds time) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(time).count();
}

}  // namespace

/// Gives the waits to the mixin.
LiveLink::LiveLink(LiveSettings settings, LiveEvents events)
    : Reconnecting(settings.waits), settings_(std::move(settings)), events_(std::move(events)) {}

/// Reports the state only when the thread ended.
void LiveLink::stop() {
    stop_connection();
    set_state(LinkState::off, "");
}

/// Keeps the message for the thread of the link.
bool LiveLink::send(std::string message) {
    const std::lock_guard lock(mutex_);
    if (state_ != LinkState::online || outgoing_.size() >= max_outgoing) {
        return false;
    }
    outgoing_.push_back(std::move(message));
    return true;
}

/// Reads the state.
LinkState LiveLink::state() const {
    const std::lock_guard lock(mutex_);
    return state_;
}

/// Reads the text.
std::string LiveLink::message() const {
    const std::lock_guard lock(mutex_);
    return why_;
}

/// Changes only the setting.
void LiveLink::move_to(std::string url) {
    const std::lock_guard lock(mutex_);
    settings_.url = std::move(url);
}

/// The first reply to a clock request shows that the server accepted the token, so the link is online only then.
bool LiveLink::run_connection() {
    close_code_ = 0;
    auto options = [this] {
        const std::lock_guard lock(mutex_);
        return detail::websocket_options(settings_.url);
    }();
    if (!options) {
        set_state(LinkState::offline, options.error().message);
        return false;
    }
    options.value().path = settings_.path;
    options.value().tls.pinned_key = settings_.server_key;
    options.value().tls.ca_bundle = settings_.ca_bundle;
    if (!settings_.server_key.empty() && !options.value().tls.enabled) {
        set_state(LinkState::offline, "The address of a paired server must start with https://.");
        return false;
    }
    if (!settings_.token.empty()) {
        options.value().headers.emplace_back("Authorization", "Bearer " + settings_.token);
    }
    auto connected = net::connect_websocket(options.value());
    if (!connected) {
        set_state(LinkState::offline, connected.error().message);
        return false;
    }
    net::WebSocket& socket = *connected.value();
    clock_.restart();
    bool online = false;
    int clocks = 0;
    s64 next_clock = 0;
    s64 last_received = monotonic_ns();
    const auto lost = [&](const std::string& why) {
        close_code_ = socket.close_code();
        set_state(LinkState::offline, why);
        return online;
    };
    while (!stopping()) {
        if (const s64 now = monotonic_ns(); now >= next_clock) {
            if (auto sent = socket.send_text(clock_request(now)); !sent) {
                return lost(sent.error().message);
            }
            next_clock = now + (++clocks < fast_clocks ? fast_clock_ns : to_ns(settings_.clock_every));
        }
        for (const std::string& message : take_messages()) {
            if (auto sent = socket.send_text(message); !sent) {
                return lost(sent.error().message);
            }
        }
        auto received = socket.receive(step_ms);
        const s64 now = monotonic_ns();
        if (!received) {
            return lost(received.error().message);
        }
        if (!received.value()) {
            if (now - last_received > to_ns(settings_.silence)) {
                return lost("The server does not answer.");
            }
            continue;
        }
        last_received = now;
        if (const auto sample = read_clock_reply(*received.value(), now)) {
            clock_.add(*sample);
            if (!online) {
                online = true;
                set_state(LinkState::online, "");
            }
        } else if (events_.on_message) {
            events_.on_message(*received.value());
        }
    }
    return online;
}

/// Calls the event outside the lock, so that the event can use the link.
void LiveLink::set_state(LinkState state, const std::string& why) {
    {
        const std::lock_guard lock(mutex_);
        const bool same = state_ == state && why_ == why;
        state_ = state;
        why_ = why;
        if (state != LinkState::online) {
            outgoing_.clear();
        }
        if (same) {
            return;
        }
    }
    if (events_.on_state) {
        events_.on_state(state, why);
    }
}

/// Moves the queue out of the lock.
std::deque<std::string> LiveLink::take_messages() {
    const std::lock_guard lock(mutex_);
    return std::exchange(outgoing_, {});
}

}  // namespace dc::client
