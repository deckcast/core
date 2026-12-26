// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The connection of the live rules with a network. Only the servers use it.

#include <deckcast/server/live.hpp>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace dc::server {

class HttpServer;

/// Moves the messages of one connection. DrogonServer has one for the network, and the tests have their own.
class LiveTransport {
public:
    /// Releases the connection.
    virtual ~LiveTransport() = default;

    LiveTransport(const LiveTransport&) = delete;
    LiveTransport& operator=(const LiveTransport&) = delete;

    /// Sends a message. Any thread can call it.
    virtual void send(std::string_view message) = 0;

    /// Sends the close code and closes the connection.
    virtual void close(u16 code, std::string_view why) = 0;

protected:
    /// Makes the base part.
    LiveTransport() = default;
};

/// A connection with its queue of messages.
class LiveSession final : public LiveConnection, public std::enable_shared_from_this<LiveSession> {
public:
    /// Keeps the parts. HttpServer makes the sessions.
    LiveSession(HttpServer& server, const LiveRoute& route, HttpRequest request,
                std::shared_ptr<LiveTransport> transport);

    /// Sends when the connection is open.
    void send(std::string_view message) override;

    /// Closes and ends the session.
    void close(CloseCode code, std::string_view why) override;

    /// Gives the caller. It is empty before the sign-in.
    [[nodiscard]] const Caller& caller() const noexcept override { return caller_; }

    /// Gives the channel. It is empty before the sign-in.
    [[nodiscard]] s64 channel() const noexcept override { return channel_; }

private:
    friend class HttpServer;

    /// What happened on the connection.
    struct Event {
        enum class Kind { open, message, end } kind;
        std::string message;
        s64 time_ns{0};
    };

    /// Gives the transport while the connection is open.
    [[nodiscard]] std::shared_ptr<LiveTransport> transport() const;

    HttpServer& server_;
    const LiveRoute& route_;
    HttpRequest request_;
    Caller caller_;
    s64 channel_{all_channels};
    mutable std::mutex mutex_;
    std::shared_ptr<LiveTransport> transport_;  ///< Null after the end.
    std::deque<Event> events_;                  ///< What the worker must do.
    bool working_{false};                       ///< A worker uses the events.
    std::atomic<bool> open_{false};             ///< The caller signed in.
    std::atomic<s64> heard_ns_{0};              ///< The time of the last sign of life.
};

}  // namespace dc::server
