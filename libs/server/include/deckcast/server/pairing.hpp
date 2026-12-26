// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The program side of the pairing: the screens that wait for their code. See dc_client for the other side.

#include <deckcast/base/result.hpp>
#include <deckcast/client/pairing.hpp>
#include <deckcast/server/live.hpp>

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::server {

/// A screen that shows a code now.
struct WaitingScreen {
    std::string device;  ///< The ID of the screen.
    std::string name;    ///< The name that it had before, or a name of its hardware.
};

/// Pairs screens with a program.
class PairingDesk {
public:
    /// Makes the token of a screen. Called when a person typed the correct code. name is the new name.
    using IssueToken = std::function<Result<std::string>(const std::string& device, const std::string& name)>;

    /// Changes the fingerprint. Call it before the server starts.
    void set_server_key(std::string server_key) { server_key_ = std::move(server_key); }

    /// Keeps the name of the program and the fingerprint of its key (see key_fingerprint()).
    PairingDesk(std::string server, std::string server_key, IssueToken issue);

    /// Gives the open route "/api/v1/pair" for Api::live. The desk must live longer than the server.
    [[nodiscard]] LiveRoute route();

    /// Gives the screens that wait. A computer on the network can send any name here, so show it only as text.
    [[nodiscard]] std::vector<WaitingScreen> waiting() const;

    /// Pairs the screen that shows a code and gives it a name. It is slow (about 0.1 s for each waiting screen), so
    /// call it on a worker thread. Gives the screen, or ErrorCode::not_found when no screen shows the code.
    [[nodiscard]] Result<WaitingScreen> pair(std::string_view code, const std::string& name);

private:
    /// A connection and its first message.
    struct Waiting {
        LivePtr connection;
        client::PairingHello hello;
    };

    /// Keeps a new offer of a screen.
    void add(const LivePtr& connection, std::string_view message);

    /// Forgets a connection.
    void remove(const LivePtr& connection);

    std::string server_;
    std::string server_key_;
    IssueToken issue_;
    mutable std::mutex mutex_;
    std::vector<Waiting> waiting_;
};

}  // namespace dc::server
