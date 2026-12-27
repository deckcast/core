// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// All that a program needs for its screens: the database, the certificate, the web server and the announcement on the
/// local network.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/pool.hpp>
#include <deckcast/net/local_service.hpp>
#include <deckcast/server/screen_desk.hpp>
#include <deckcast/server/server.hpp>
#include <deckcast/venue_screens/room_screens.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace dc::venue_screens {

/// The settings of the service.
struct ScreenServiceSettings {
    std::filesystem::path folder;  ///< The folder for the database, the certificate and its key.
    std::string name;              ///< The name on the network, for example "Vox on BAR-PC". It must be unique.
    std::string product;           ///< The product in lower-case letters, for example "vox".
    u16 port{0};                   ///< The TCP port. Use a fixed port, because a person can type it on a screen.
    ScreenChoice first;            ///< The choice for a new screen.
    net::LocalNetwork network;     ///< The network for the announcement. Tests use a different one.
    server::PlainPort plain{};     ///< A second port with no certificate, for a page of a different part.
};

/// Runs the server for the screens of one program, until it is destroyed.
class ScreenService {
public:
    /// Adds the routes of other parts to the same server, because a program can have only one web server.
    using AddRoutes = std::function<void(server::Api&)>;

    /// Opens the database, makes the certificate at the first start, opens the port and tells the network. The first
    /// start needs some tenths of a second.
    [[nodiscard]] static Result<std::unique_ptr<ScreenService>> start(const ScreenServiceSettings& settings,
                                                                      const AddRoutes& add_routes = {});

    /// Makes the service in memory with no port and no network, for a picture of the program and for tests. No screen
    /// can connect.
    [[nodiscard]] static Result<std::unique_ptr<ScreenService>> offline(const ScreenChoice& first);

    /// Closes the port, then all the other parts.
    ~ScreenService();

    ScreenService(const ScreenService&) = delete;
    ScreenService& operator=(const ScreenService&) = delete;

    /// Gives the screens.
    [[nodiscard]] RoomScreens& screens() noexcept { return *screens_; }

    /// Gives the TCP port, or 0 for a service with no port.
    [[nodiscard]] u16 port() const noexcept { return web_ ? web_->port() : 0; }

    /// Gives the TCP port with no certificate, or 0 when there is none.
    [[nodiscard]] u16 plain_port() const noexcept { return web_ ? web_->plain_port() : 0; }

private:
    /// Only start() makes the service.
    ScreenService() = default;

    /// Opens the database and makes the desk and the screens. key is the fingerprint of the key of the server.
    [[nodiscard]] Result<void> open(const db::Config& database, const ScreenServiceSettings& settings, std::string key);

    // Each part uses the parts above it.
    std::unique_ptr<db::ConnectionPool> pool_;
    std::unique_ptr<server::ScreenDesk> desk_;
    std::unique_ptr<RoomScreens> screens_;
    std::unique_ptr<server::HttpServer> web_;
};

/// Gives the name of a program on this computer for the network, for example "Vox on BAR-PC".
[[nodiscard]] std::string service_name(const std::string& program);

}  // namespace dc::venue_screens
