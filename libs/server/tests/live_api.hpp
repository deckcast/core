// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A live route and a transport with no network, for the tests of dc_server.

#include <deckcast/server/local_server.hpp>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

#include "sample_api.hpp"

namespace dc::server::test {

/// A list that more than one thread can use. A test can wait for its size.
class Lines {
public:
    /// Adds a line.
    void add(std::string line) {
        const std::lock_guard lock(mutex_);
        lines_.push_back(std::move(line));
        changed_.notify_all();
    }

    /// Waits up to 5 seconds until the list has a number of lines, and gives the list.
    std::vector<std::string> wait(usize count) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, std::chrono::seconds(5), [&] { return lines_.size() >= count; });
        return lines_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::string> lines_;
};

/// Keeps what the server sends.
class FakeTransport final : public LiveTransport {
public:
    /// Keeps the message.
    void send(std::string_view message) override { sent.add(std::string(message)); }

    /// Keeps the code.
    void close(u16 code, std::string_view /*why*/) override { closed.add(std::to_string(code)); }

    Lines sent;    ///< The messages.
    Lines closed;  ///< The close codes.
};

/// Makes the sample API with the live route "/api/v1/live". It keeps its connections in the hub and answers each
/// message.
inline Api live_api(TestTokens& tokens, LiveHub& hub, Lines& events) {
    Api api = sample_api(tokens);
    LiveRoute route;
    route.path = "/api/v1/live";
    route.permission = "read";
    route.on_open = [&](const LivePtr& c) {
        hub.add(c);
        events.add("open " + c->caller().name);
    };
    route.on_message = [&](const LivePtr& c, const std::string& message) {
        if (message == "throw") {
            throw std::runtime_error("a test");
        }
        c->send("echo " + message);
    };
    route.on_close = [&](const LivePtr& c) {
        hub.remove(c);
        events.add("close " + c->caller().name);
    };
    api.live.push_back(std::move(route));
    return api;
}

}  // namespace dc::server::test
