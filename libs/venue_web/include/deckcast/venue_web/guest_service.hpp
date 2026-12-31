// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// All that a program needs for the guest page: the stores in the shared database, the songs, the rules and the web
/// page.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/library/song_requests.hpp>
#include <deckcast/server/router.hpp>
#include <deckcast/venue/guest_desk.hpp>
#include <deckcast/venue/guest_store.hpp>
#include <deckcast/venue/quiz_store.hpp>
#include <deckcast/venue/singer_store.hpp>
#include <deckcast/venue/song_pool.hpp>
#include <deckcast/venue_web/guest_site.hpp>

#include <memory>
#include <string>

namespace dc::venue_web {

/// The parts of the guest page of one program. The page has no night until set_night().
class GuestService {
public:
    /// What the program gives to the service.
    struct Options {
        std::string app;                ///< The name of the program in the change log, for example "vox".
        GuestSiteOptions site;          ///< The options of the page.
        venue::SongPool songs;          ///< The songs that a guest can request. With no song, the part is off.
        venue::SongPool songs_to_sing;  ///< The songs that a guest can sing. With no song, the part is off.
    };

    /// Opens the stores. Each one has a connection of its own, because the threads of the server use them.
    [[nodiscard]] static Result<std::unique_ptr<GuestService>> open(const db::Config& database, Options options);

    GuestService(const GuestService&) = delete;
    GuestService& operator=(const GuestService&) = delete;

    /// Adds the page to a server. The service must live longer than the server.
    void add_routes(server::Router& router) { site_.add_routes(router); }

    /// Uses the settings of the staff.
    void apply(const venue::GuestSettings& settings);

    /// Tells if there are songs that a guest can request.
    [[nodiscard]] bool has_songs() const noexcept { return !songs_.songs().empty(); }
    /// Tells if there are songs that a guest can sing.
    [[nodiscard]] bool has_songs_to_sing() const noexcept { return !songs_to_sing_.songs().empty(); }

    /// Gives the page, for the night, the songs that play and the number of phones.
    [[nodiscard]] GuestSite& site() noexcept { return site_; }

private:
    /// The open stores.
    struct Stores {
        std::unique_ptr<venue::GuestStore> guests;
        std::unique_ptr<library::RequestStore> requests;
        std::unique_ptr<venue::SingerStore> singers;
        std::unique_ptr<venue::QuizStore> quiz;
    };

    /// Keeps the stores and the songs.
    GuestService(Stores stores, Options options);

    // Each part uses the parts above it.
    Stores stores_;
    venue::SongPool songs_;
    venue::SongPool songs_to_sing_;
    venue::GuestDesk desk_;
    GuestSite site_;
};

/// Gives the address of the page for a phone, for example "http://192.168.1.20:8660/tonight". Gives an empty text for
/// the port 0 and for a computer with no network.
[[nodiscard]] std::string guest_address(const std::string& host, u16 port);

}  // namespace dc::venue_web
