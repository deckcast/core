// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A guest page with a night, 100 synthetic songs and synthetic phones, for the tests and the benchmarks of
/// dc_venue_web.

#include <deckcast/server/local_server.hpp>
#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue_web/guest_site.hpp>

#include "database_file.hpp"
#include "night_test_util.hpp"
#include "pool_test_util.hpp"

#include <atomic>
#include <memory>
#include <string>
#include <utility>

namespace dc::venue_web::test {

using venue::test::at;

/// A guest page and all that it uses. The clock stands still until a test moves it.
struct SampleSite {
    /// Makes the page in a new database file. Phones from one address have no limit, because all the phones of a test
    /// have the same address.
    explicit SampleSite(const char* name, s64 new_phones = 1'000'000) : file(name) {
        db::Config config;
        config.file = file.path();
        nights = venue::NightStore::open(config, "vox").value();
        guests = venue::GuestStore::open(config, "vox").value();
        singers = venue::SingerStore::open(config, "vox").value();
        quiz = venue::QuizStore::open(config, "vox").value();
        requests = library::RequestStore::open(config, "floor", "vox").value();
        night = nights->add_night(venue::test::sample_night()).value();
        venue::GuestRules rules;
        rules.blocked_words = {"darn"};
        desk = std::make_unique<venue::GuestDesk>(
            night, venue::GuestDesk::Sources{*guests, *requests, *singers, *quiz, pool, pool}, rules);
        GuestSiteOptions options;
        options.new_phones = new_phones;
        options.venue = "The Anchor";
        options.now = [this] { return now_ms.load(); };
        site = std::make_unique<GuestSite>(GuestSite::Sources{*desk, *requests, *singers, *quiz, pool, pool}, options);
    }

    db::test::DatabaseFile file;                           ///< The database.
    venue::SongPool pool{venue::test::random_songs(100)};  ///< The songs.
    std::unique_ptr<venue::NightStore> nights;             ///< The nights.
    std::unique_ptr<venue::GuestStore> guests;             ///< The phones and the messages.
    std::unique_ptr<venue::SingerStore> singers;           ///< The singers.
    std::unique_ptr<venue::QuizStore> quiz;                ///< The quiz.
    std::unique_ptr<library::RequestStore> requests;       ///< The requests.
    venue::NightId night{0};                               ///< The night.
    std::unique_ptr<venue::GuestDesk> desk;                ///< The rules.
    std::atomic<s64> now_ms{at(0)};                        ///< The clock.
    std::unique_ptr<GuestSite> site;                       ///< The page.
};

/// Makes a request of a phone for a path below the page.
inline server::HttpRequest request(std::string method, const std::string& path, const std::string& cookie = {}) {
    server::HttpRequest r;
    r.method = std::move(method);
    const usize query = path.find('?');
    r.path = std::string(guest_path) + path.substr(0, query);
    if (query != std::string::npos) {
        r.query = path.substr(query + 1);
    }
    r.address = "192.0.2.1";
    r.headers.emplace_back("content-type", "application/json");
    if (!cookie.empty()) {
        r.headers.emplace_back("cookie", cookie);
    }
    return r;
}

/// Gives the cookie of a reply in the form that a browser sends back, or an empty text.
inline std::string cookie_of(const net::Fields& headers) {
    for (const auto& [name, value] : headers) {
        if (name == "Set-Cookie") {
            return value.substr(0, value.find(';'));
        }
    }
    return {};
}

}  // namespace dc::venue_web::test
