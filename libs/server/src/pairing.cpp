// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/slow_key.hpp>
#include <deckcast/server/pairing.hpp>

#include <algorithm>
#include <utility>

namespace dc::server {

namespace {

/// The most screens that wait. Each one costs time in pair(), and the route needs no sign-in.
constexpr usize max_waiting = 32;

}  // namespace

/// Keeps the values.
PairingDesk::PairingDesk(std::string server, std::string server_key, IssueToken issue)
    : server_(std::move(server)), server_key_(std::move(server_key)), issue_(std::move(issue)) {}

/// The screens have no token yet, so the route is open.
LiveRoute PairingDesk::route() {
    LiveRoute route;
    route.path = "/api/v1/pair";
    route.access = Access::open;
    route.on_message = [this](const LivePtr& connection, const std::string& message) { add(connection, message); };
    route.on_close = [this](const LivePtr& connection) { remove(connection); };
    return route;
}

/// Copies the names.
std::vector<WaitingScreen> PairingDesk::waiting() const {
    const std::lock_guard lock(mutex_);
    std::vector<WaitingScreen> out;
    for (const Waiting& w : waiting_) {
        out.push_back({w.hello.device, w.hello.name});
    }
    return out;
}

/// Compares the proof of each screen. A wrong code stays in this program: no screen gets an answer, so that the codes
/// of the other screens stay.
Result<WaitingScreen> PairingDesk::pair(std::string_view text, const std::string& name) {
    const auto code = client::read_pairing_code(text);
    if (!code) {
        return Error{ErrorCode::invalid_argument, "A code has 8 letters and digits, for example K7QM-3XPD."};
    }
    std::vector<Waiting> all;
    {
        const std::lock_guard lock(mutex_);
        all = waiting_;
    }
    for (const Waiting& w : all) {
        const auto key = client::PairingKey::make(*code, w.hello.nonce);
        if (!key || !client::same_secret(w.hello.proof, key.value().proof(w.hello, server_key_))) {
            continue;
        }
        auto token = issue_(w.hello.device, name);
        if (!token) {
            return token.error();
        }
        client::PairingReply reply{name, server_, std::move(token).value(), ""};
        reply.proof = key.value().proof(reply, w.hello.device, server_key_);
        w.connection->send(client::to_message(reply));
        remove(w.connection);
        return WaitingScreen{w.hello.device, name};
    }
    return Error{ErrorCode::not_found, "No screen shows this code."};
}

/// A new message of the same connection replaces the old one: the screen has a new code.
void PairingDesk::add(const LivePtr& connection, std::string_view message) {
    auto hello = client::read_pairing_hello(message);
    if (!hello) {
        connection->close(CloseCode::normal, hello.error().message);
        return;
    }
    bool full = false;
    {
        const std::lock_guard lock(mutex_);
        const auto known = std::ranges::find(waiting_, connection, &Waiting::connection);
        if (known != waiting_.end()) {
            known->hello = std::move(hello).value();
        } else if (waiting_.size() < max_waiting) {
            waiting_.push_back({connection, std::move(hello).value()});
        } else {
            full = true;
        }
    }
    if (full) {
        connection->close(CloseCode::unavailable, "Too many screens wait for their code.");
    }
}

/// Removes the entry of the connection.
void PairingDesk::remove(const LivePtr& connection) {
    const std::lock_guard lock(mutex_);
    std::erase_if(waiting_, [&connection](const Waiting& w) { return w.connection == connection; });
}

}  // namespace dc::server
