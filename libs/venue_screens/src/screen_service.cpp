// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/screen_service.hpp>

#include <deckcast/base/process.hpp>
#include <deckcast/server/certificate.hpp>
#include <deckcast/server/tokens.hpp>

#include <system_error>
#include <utility>

namespace dc::venue_screens {

/// Sends the pictures before the port opens, so that a screen that returns gets its picture at once.
Result<std::unique_ptr<ScreenService>> ScreenService::start(const ScreenServiceSettings& settings,
                                                            const AddRoutes& add_routes) {
    std::error_code failed;
    std::filesystem::create_directories(settings.folder, failed);
    if (failed) {
        return fail(ErrorCode::io, "Cannot make the folder of the screens: " + failed.message());
    }
    server::ServerOptions options;
    options.settings.listen = "0.0.0.0";
    options.settings.port = settings.port;
    options.plain = settings.plain;
    if (const auto made = server::use_own_certificate(options.settings, settings.folder, settings.name); !made) {
        return made.error();
    }
    const auto key = server::key_fingerprint(options.settings.tls_cert);
    if (!key) {
        return key.error();
    }

    db::Config database;
    database.file = settings.folder / "screens.db";
    std::unique_ptr<ScreenService> service(new ScreenService());
    if (const auto opened = service->open(database, settings, key.value()); !opened) {
        return opened.error();
    }

    server::Api api;
    service->desk_->add_to(api);
    if (add_routes) {
        add_routes(api);
    }
    auto web = server::make_web_server(std::move(api), std::move(options));
    if (!web) {
        return web.error();
    }
    service->web_ = std::move(web).value();
    if (const auto started = service->web_->start(); !started) {
        return started.error();
    }
    if (const auto announced = service->desk_->announce(service->web_->port(), settings.network); !announced) {
        return announced.error();
    }
    return service;
}

/// An empty configuration is a database in memory.
Result<std::unique_ptr<ScreenService>> ScreenService::offline(const ScreenChoice& first) {
    ScreenServiceSettings settings;
    settings.first = first;
    std::unique_ptr<ScreenService> service(new ScreenService());
    const auto opened = service->open({}, settings, {});
    return opened ? Result<std::unique_ptr<ScreenService>>(std::move(service)) : opened.error();
}

/// The choices have a connection of their own, because one thread keeps it open.
Result<void> ScreenService::open(const db::Config& database, const ScreenServiceSettings& settings, std::string key) {
    // Each connection to a database in memory gets a database of its own, so there is only one.
    auto pool = db::ConnectionPool::create(database, database.file.empty() ? 1 : 4);
    if (!pool) {
        return pool.error();
    }
    pool_ = std::move(pool).value();
    const server::UseConnection use = server::connections_of(*pool_);
    if (const auto installed = use(server::install_server_schema); !installed) {
        return installed.error();
    }
    auto connection = db::Connection::open(database);
    if (!connection) {
        return connection.error();
    }
    auto store = ScreenStore::open(std::move(connection).value(), settings.product);
    if (!store) {
        return store.error();
    }
    desk_ = std::make_unique<server::ScreenDesk>(
        server::ScreenDeskSettings{settings.name, settings.product, std::move(key)}, use);
    screens_ = std::make_unique<RoomScreens>(*desk_, std::move(store).value(), settings.first);
    return screens_->load();
}

/// The server uses the desk, so it ends first.
ScreenService::~ScreenService() {
    if (web_) {
        web_->stop();
    }
    web_.reset();
}

/// The name of the computer makes the name unique.
std::string service_name(const std::string& program) {
    return program + " on " + computer_name();
}

}  // namespace dc::venue_screens
