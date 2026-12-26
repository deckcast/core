// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A link for live messages: a WebSocket connection that stays open and comes back after a failure.

#include <deckcast/client/reconnecting.hpp>
#include <deckcast/client/server_link.hpp>
#include <deckcast/client/shared_clock.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace dc::client {

/// The settings of a live link.
struct LiveSettings {
    std::string url;                   ///< The address of the server, for example "https://192.168.1.20:8650".
    std::string token;                 ///< The token of this program or screen.
    std::string server_key;            ///< The key of the server from the pairing. Empty checks the certificate.
    std::string ca_bundle;             ///< A file with trusted issuers, when server_key is empty.
    std::string path{"/api/v1/live"};  ///< The path of the live route.
    RetryWaits waits;                  ///< The waits between two tries.
    std::chrono::milliseconds clock_every{2000};  ///< The time between two comparisons of the clocks.
    std::chrono::milliseconds silence{8000};      ///< A server that sends nothing for this time is away.
};

/// What a program does with a live link. The thread of the link calls these functions.
struct LiveEvents {
    std::function<void(std::string_view)> on_message;                       ///< A message arrived.
    std::function<void(LinkState state, const std::string& why)> on_state;  ///< The link came up or went down.
};

/// Keeps one live connection to a server. All functions are safe on the UI thread, except stop(), which waits.
class LiveLink final : private Reconnecting {
public:
    /// Keeps the settings. start() connects.
    LiveLink(LiveSettings settings, LiveEvents events);

    /// Closes the connection.
    ~LiveLink() override { stop(); }

    /// Connects, and connects again after each failure.
    void start() { start_connection(); }

    /// Closes the connection and waits for the thread. Do not call it from an event.
    void stop();

    /// Sends a message. Gives false when the link is not online, or when too many messages wait.
    bool send(std::string message);

    /// Gives the state.
    [[nodiscard]] LinkState state() const;

    /// Gives the cause of the last failure, or an empty text.
    [[nodiscard]] std::string message() const;

    /// Gives the close code that the server sent at the end of the last connection, or 0. 4401 is a token that the
    /// server does not accept. An event can read it.
    [[nodiscard]] u16 close_code() const noexcept { return close_code_; }

    /// Changes the address, for a server that has a new one. The next try uses it.
    void move_to(std::string url);

    /// Gives the clock of the server.
    [[nodiscard]] const SharedClock& clock() const noexcept { return clock_; }

private:
    /// Connects and moves the messages until the connection ends.
    [[nodiscard]] bool run_connection() override;

    /// Keeps a state and reports a change.
    void set_state(LinkState state, const std::string& why);

    /// Takes the messages that wait.
    [[nodiscard]] std::deque<std::string> take_messages();

    LiveSettings settings_;
    LiveEvents events_;
    SharedClock clock_;
    std::atomic<u16> close_code_{0};
    mutable std::mutex mutex_;
    std::deque<std::string> outgoing_;
    LinkState state_{LinkState::off};
    std::string why_;
};

}  // namespace dc::client
