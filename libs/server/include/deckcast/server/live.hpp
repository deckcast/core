// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Live messages: connections that stay open, for example from a screen or a studio program.

#include <deckcast/base/types.hpp>
#include <deckcast/server/router.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace dc::server {

/// Why a server closed a live connection. The numbers from 4000 belong to DeckCast: 4000 and the HTTP status.
enum class CloseCode : u16 {
    normal = 1000,         ///< The work is done.
    away = 1001,           ///< The server is off.
    too_fast = 1008,       ///< The caller sends messages faster than the server can use them.
    signed_out = 4401,     ///< The sign-in is wrong, or the token was revoked.
    not_permitted = 4403,  ///< The role of the caller does not permit this.
    unavailable = 4503,    ///< The server has too much work.
};

/// One open connection. All functions are safe on each thread, and they do nothing after the end of the connection.
class LiveConnection {
public:
    /// Releases the connection.
    virtual ~LiveConnection() = default;

    LiveConnection(const LiveConnection&) = delete;
    LiveConnection& operator=(const LiveConnection&) = delete;

    /// Sends a text message. It does not wait for the network.
    virtual void send(std::string_view message) = 0;

    /// Closes the connection.
    virtual void close(CloseCode code, std::string_view why) = 0;

    /// Gives who sent the request.
    [[nodiscard]] virtual const Caller& caller() const noexcept = 0;

    /// Gives the channel of the connection, or all_channels when its route has no channel.
    [[nodiscard]] virtual s64 channel() const noexcept { return all_channels; }

protected:
    /// Makes the base part.
    LiveConnection() = default;
};

/// A shared connection. A program can keep it.
using LivePtr = std::shared_ptr<LiveConnection>;

/// A path for live connections.
///
/// The functions run on the worker threads. For one connection they run one after the other, in the order of the
/// messages. For two connections they can run at the same time.
struct LiveRoute {
    std::string path;                                             ///< The complete path, with no named parts.
    std::string permission;                                       ///< The permission that the caller needs.
    std::function<void(const LivePtr&)> on_open;                  ///< The caller signed in. Can be empty.
    std::function<void(const LivePtr&, std::string)> on_message;  ///< A message arrived. Can be empty.
    std::function<void(const LivePtr&)> on_close;                 ///< The connection ended. Can be empty.
    Access access{Access::signed_in};                             ///< Who can use the route.
    /// The name in the query with the ID of the channel, for example "channel" for "/api/v1/live?channel=3". The caller
    /// then needs the permission on this channel. Empty needs the permission on all the channels.
    std::string channel{};
};

/// Keeps the open connections of a program, for example all the screens, and sends to many of them. All functions are
/// safe on each thread.
class LiveHub {
public:
    /// Selects connections, for example by their caller or their channel.
    using Filter = std::function<bool(const LiveConnection&)>;

    /// Adds a connection. Call it from LiveRoute::on_open.
    void add(LivePtr connection);

    /// Removes a connection. Call it from LiveRoute::on_close.
    void remove(const LivePtr& connection);

    /// Sends a message to all the connections. Gives their number.
    usize send(std::string_view message) const;

    /// Sends a message to the connections for which the filter gives true, for example one screen. Gives their number.
    usize send(std::string_view message, const Filter& filter) const;

    /// Closes the connections for which the filter gives true, for example of a token that was revoked.
    usize close(CloseCode code, std::string_view why, const Filter& filter) const;

    /// Gives the callers.
    [[nodiscard]] std::vector<Caller> callers() const;

private:
    /// Copies the list, so that no network function runs under the lock.
    [[nodiscard]] std::vector<LivePtr> list() const;

    mutable std::mutex mutex_;
    std::vector<LivePtr> connections_;
};

/// Gives the clock that the screens follow, in nanoseconds. It never goes back.
[[nodiscard]] s64 live_time_ns() noexcept;

}  // namespace dc::server
