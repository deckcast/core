// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A new screen with no network, for the tests of the libraries that pair screens.

#include <deckcast/client/pairing.hpp>
#include <deckcast/server/local_server.hpp>
#include <deckcast/server/screen_desk.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include "live_api.hpp"

namespace dc::server::test {

/// Opens a live connection with a fake transport.
inline std::shared_ptr<LiveSession> connect(LocalServer& server, std::string_view path,
                                            const std::shared_ptr<FakeTransport>& transport,
                                            const std::string& token = {}) {
    return server.live_opened(request("GET", std::string(path), token), transport);
}

/// A new screen that shows a code until it is destroyed.
class ScreenOffer {
public:
    /// Offers a code of 8 characters to a desk whose key is "key", and waits until the desk has it.
    ScreenOffer(LocalServer& server, const ScreenDesk& desk, std::string_view code) : server_(server) {
        session_ = connect(server, "/api/v1/pair", transport_);
        client::PairingHello hello{"device", "New", "nonce", ""};
        hello.proof = client::PairingKey::make(code, hello.nonce).value().proof(hello, "key");
        server.live_message(session_, client::to_message(hello));
        for (int i = 0; desk.waiting().empty() && i < 2000; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    /// Ends the connection.
    ~ScreenOffer() { server_.live_ended(session_); }

    ScreenOffer(const ScreenOffer&) = delete;
    ScreenOffer& operator=(const ScreenOffer&) = delete;

    /// Waits for the token that the desk gives after the pairing.
    [[nodiscard]] std::string token() const {
        const auto sent = transport_->sent.wait(1);
        const auto reply = client::read_pairing_reply(sent.empty() ? "" : sent[0]);
        return reply ? reply.value().token : "";
    }

private:
    LocalServer& server_;
    std::shared_ptr<FakeTransport> transport_{std::make_shared<FakeTransport>()};
    std::shared_ptr<LiveSession> session_;
};

}  // namespace dc::server::test
