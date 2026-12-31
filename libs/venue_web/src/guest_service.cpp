// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_web/guest_service.hpp>

#include <utility>

namespace dc::venue_web {

/// The requests go to the list of the DJ, also from the page of Vox.
Result<std::unique_ptr<GuestService>> GuestService::open(const db::Config& database, Options options) {
    auto guests = venue::GuestStore::open(database, options.app);
    if (!guests) {
        return guests.error();
    }
    auto requests = library::RequestStore::open(database, "floor", options.app);
    if (!requests) {
        return requests.error();
    }
    auto singers = venue::SingerStore::open(database, options.app);
    if (!singers) {
        return singers.error();
    }
    auto quiz = venue::QuizStore::open(database, options.app);
    if (!quiz) {
        return quiz.error();
    }
    Stores stores{std::move(guests).value(), std::move(requests).value(), std::move(singers).value(),
                  std::move(quiz).value()};
    return std::unique_ptr<GuestService>(new GuestService(std::move(stores), std::move(options)));
}

/// The rules of the first settings apply at once, so that a part with no song is never on.
GuestService::GuestService(Stores stores, Options options)
    : stores_(std::move(stores)),
      songs_(std::move(options.songs)),
      songs_to_sing_(std::move(options.songs_to_sing)),
      desk_(0, {*stores_.guests, *stores_.requests, *stores_.singers, *stores_.quiz, songs_, songs_to_sing_}),
      site_({desk_, *stores_.requests, *stores_.singers, *stores_.quiz, songs_, songs_to_sing_},
            std::move(options.site)) {
    apply({});
}

/// A guest cannot select a song from an empty list, so the page does not show that part.
void GuestService::apply(const venue::GuestSettings& settings) {
    site_.change([this, settings](venue::GuestDesk& desk) {
        settings.apply(desk);
        desk.songs.hours().on = settings.songs_on && has_songs();
        desk.singing.hours().on = settings.singing_on && has_songs_to_sing();
    });
}

/// The port has plain HTTP, because a phone does not know the certificate of the program.
std::string guest_address(const std::string& host, u16 port) {
    return host.empty() || port == 0 ? std::string()
                                     : "http://" + host + ":" + std::to_string(port) + std::string(guest_path);
}

}  // namespace dc::venue_web
