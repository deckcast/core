// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A server with no network, for tests. It has the same rules as the web server.

#include <deckcast/server/server.hpp>

#include <future>
#include <string>
#include <utility>

namespace dc::server {

/// Answers requests from the same program.
class LocalServer final : public HttpServer {
public:
    /// Keeps the API. Call start() before the first request.
    explicit LocalServer(Api api, ServerOptions options = {}) : HttpServer(std::move(api), std::move(options)) {}

    /// Ends the open requests.
    ~LocalServer() override {
        stop();
        finish_requests();
    }

    LocalServer(const LocalServer&) = delete;
    LocalServer& operator=(const LocalServer&) = delete;

    /// Sends a request and waits for the reply. The body must stay valid for the time of the call.
    [[nodiscard]] HttpReply send(HttpRequest request) {
        std::promise<HttpReply> reply;
        handle(std::move(request), [&reply](HttpReply r) { reply.set_value(std::move(r)); });
        return reply.get_future().get();
    }

    using HttpServer::close_live;
    using HttpServer::live_ended;
    using HttpServer::live_message;
    using HttpServer::live_opened;

    /// Has no port.
    [[nodiscard]] u16 port() const noexcept override { return 0; }

protected:
    /// Has nothing to open.
    [[nodiscard]] Result<void> open() override { return {}; }
};

}  // namespace dc::server
