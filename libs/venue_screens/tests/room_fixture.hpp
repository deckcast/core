// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The screens of a room with no network, for the tests of dc_venue_screens and dc_venue_ui.

#include <deckcast/venue_screens/room_screens.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "screen_offer.hpp"

namespace dc::venue_screens::test {

/// The code of each new screen of the tests.
inline constexpr const char* code = "AAAA2222";

/// A desk, its server and its database, and the screens of the room. A failure gives a null pointer in screens.
struct Room {
    /// Opens the parts. config is the database of the choices. first is the choice for a new screen.
    explicit Room(db::Config config, ScreenChoice first = {}) : database(std::move(config)) {
        server::Api api;
        desk.add_to(api);
        web = std::make_unique<server::LocalServer>(std::move(api));
        (void)web->start();
        restart(first);
    }

    /// Makes the screens of the room again with the same database, as after a restart of the program.
    void restart(ScreenChoice first = {}) {
        screens.reset();
        auto connection = db::Connection::open(database);
        if (!connection) {
            return;
        }
        auto store = ScreenStore::open(std::move(connection).value(), "vox");
        if (store) {
            screens = std::make_unique<RoomScreens>(desk, std::move(store).value(), first);
            (void)screens->load();
        }
    }

    /// Pairs a new screen and gives its token.
    std::string pair(const std::string& name) {
        const server::test::ScreenOffer offer(*web, desk, code);
        return screens->pair(code, name) ? offer.token() : "";
    }

    /// Connects a paired screen.
    std::shared_ptr<server::test::FakeTransport> connect(const std::string& token) {
        auto transport = std::make_shared<server::test::FakeTransport>();
        sessions.push_back(server::test::connect(*web, client::screen_live_path, transport, token));
        return transport;
    }

    db::Config database;              ///< The database of the choices.
    server::test::TestTokens tokens;  ///< The database of the desk.
    server::ScreenDesk desk{{"Vox on BAR-PC", "vox", "key"}, server::connections_of(*tokens.pool)};
    std::unique_ptr<server::LocalServer> web;
    std::unique_ptr<RoomScreens> screens;
    std::vector<std::shared_ptr<server::LiveSession>> sessions;
};

}  // namespace dc::venue_screens::test
