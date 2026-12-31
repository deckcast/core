// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The web page on which guests ask for songs, vote, sign up to sing, send messages and play the quiz on a phone. It
/// needs no app and no sign-in. A phone gets a random key in a cookie, and dc_venue decides what the phone can do.

#include <deckcast/base/types.hpp>
#include <deckcast/library/song_requests.hpp>
#include <deckcast/server/router.hpp>
#include <deckcast/venue/guest_desk.hpp>
#include <deckcast/venue/quiz_store.hpp>
#include <deckcast/venue/singer_store.hpp>
#include <deckcast/venue/song_pool.hpp>
#include <deckcast/venue/song_search.hpp>

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue_web {

/// The address of the page after the name of the computer.
inline constexpr std::string_view guest_path = "/tonight";

/// The options of the page.
struct GuestSiteOptions {
    std::string venue{"DeckCast"};  ///< The name at the top of the page, for a night with no name of the venue.
    u32 accent{0x0b7a57};           ///< The color of the buttons, as 0xRRGGBB. White text must be easy to read on it.
    bool https{false};              ///< The server uses HTTPS. The browser then sends the key only over HTTPS.
    s64 new_phones{5};              ///< The number of new phones from one address in the time below.
    s64 window_ms{900'000};         ///< The time for new_phones. A person who removes the cookie is a new phone.
    std::function<s64()> now;       ///< Gives the time in ms since 1970. Empty uses the clock of the system.
};

/// A song that played, for the guests.
struct PlayedSong {
    std::string title;   ///< The title.
    std::string artist;  ///< The artist.
    std::string by;      ///< The DJ or the singer, or empty.
    s64 at_ms{0};        ///< When it started.
};

/// The guest page of one night.
///
/// The routes are open to each person in the network of the venue. They give only the data of the page: no route gives
/// a file, a setting or the name of a different guest. More than one thread can call this object at the same time, but
/// the stores must be for this object only.
class GuestSite {
public:
    /// What the page uses. All must live longer than the site.
    struct Sources {
        venue::GuestDesk& desk;           ///< The rules.
        library::RequestStore& requests;  ///< The requests to the DJ. The store that the desk uses.
        venue::SingerStore& singers;      ///< The singers. The store that the desk uses.
        venue::QuizStore& quiz;           ///< The quiz. The store that the desk uses.
        const venue::SongPool& songs;     ///< The songs that a guest can request.
        const venue::SongPool& to_sing;   ///< The songs that a guest can sing.
    };

    /// Makes the page.
    explicit GuestSite(const Sources& sources, GuestSiteOptions options = {});

    GuestSite(const GuestSite&) = delete;
    GuestSite& operator=(const GuestSite&) = delete;

    /// Adds the routes to the API of a server. The site must live longer than the server.
    void add_routes(server::Router& router);

    /// Tells the guests that a song started. It is also the first one of the songs that played.
    void song_started(PlayedSong song);

    /// Tells the guests that no song plays.
    void song_ended();

    /// Changes the rules or the hours while the server runs. The function runs before the next request, on its thread.
    /// Thus this call does not wait for the database, and the thread of a window can use it.
    void change(std::function<void(venue::GuestDesk&)> change);

    /// Changes the night and the name of the venue. With the night 0, the page tells that all the parts are closed. An
    /// empty name gives the name of the options. The songs that played go away, because they are of the old night.
    void set_night(venue::NightId night, std::string venue);

    /// Gives the number of phones that have the page open now.
    [[nodiscard]] usize phones_now();

private:
    /// The data that is the same for all the phones. It is read at most once a second.
    struct Shared {
        s64 read_ms{0};
        std::vector<library::SongRequest> requests;
        venue::SingerList singers;
        venue::QuizPlan quiz;
        venue::QuizTable table;  ///< The points. Empty when no quiz is on the phones.
    };

    /// An action of a guest: it gets the phone and the JSON object of the body as a text that is parsed one time.
    struct Body;
    using Action = Result<venue::GuestReply> (GuestSite::*)(const venue::GuestPhone&, const Body&, s64);

    /// Gives a handler that calls a function of this object. An exception in it becomes a 500 in the server.
    [[nodiscard]] server::Handler act(Action action);

    /// Answers with the state of the page for one phone.
    [[nodiscard]] server::HttpReply state(const server::HttpRequest& request);
    /// Answers with the songs that a search finds.
    [[nodiscard]] server::HttpReply find_songs(const server::HttpRequest& request) const;

    /// Changes the name of the guest.
    [[nodiscard]] Result<venue::GuestReply> set_name(const venue::GuestPhone& phone, const Body& body, s64 now_ms);
    /// Requests a song.
    [[nodiscard]] Result<venue::GuestReply> ask(const venue::GuestPhone& phone, const Body& body, s64 now_ms);
    /// Votes for a request.
    [[nodiscard]] Result<venue::GuestReply> vote(const venue::GuestPhone& phone, const Body& body, s64 now_ms);
    /// Adds a song to sing.
    [[nodiscard]] Result<venue::GuestReply> sign_up(const venue::GuestPhone& phone, const Body& body, s64 now_ms);
    /// Removes a song to sing.
    [[nodiscard]] Result<venue::GuestReply> withdraw(const venue::GuestPhone& phone, const Body& body, s64 now_ms);
    /// Sends a message.
    [[nodiscard]] Result<venue::GuestReply> send(const venue::GuestPhone& phone, const Body& body, s64 now_ms);

    /// Answers a question of the quiz.
    [[nodiscard]] Result<venue::GuestReply> answer(const venue::GuestPhone& phone, const Body& body, s64 now_ms);

    /// Reads the shared data again when it is old. The mutex must be locked.
    [[nodiscard]] Result<void> refresh(s64 now_ms);

    /// Runs a function before the next request. The mutex must not be locked.
    void run_later(std::function<void()> work);
    /// Locks the data for a request, and runs the functions that wait.
    [[nodiscard]] std::unique_lock<std::mutex> lock_for_request();

    /// Counts a new phone of an address. Gives false when the address has too many. The mutex must be locked.
    [[nodiscard]] bool permits_new_phone(const std::string& address, s64 now_ms);

    /// Gives the headers that set the key of a phone.
    [[nodiscard]] net::Fields key_headers(const std::string& key) const;

    Sources from_;
    GuestSiteOptions options_;
    venue::SongSearch songs_;
    venue::SongSearch to_sing_;
    std::mutex mutex_;  ///< Protects the stores, the desk and the members up to venue_. A request keeps it while it
                        ///< uses the database.
    Shared shared_;
    std::optional<PlayedSong> playing_;
    std::vector<PlayedSong> played_;               ///< The songs of tonight, the last one first.
    std::map<std::string, std::vector<s64>> new_;  ///< The times of the new phones of each address.
    std::string venue_;                            ///< The name at the top of the page.

    std::mutex quick_mutex_;                      ///< Protects the members below. No thread keeps it for a long time.
    std::vector<std::function<void()>> waiting_;  ///< The functions for the next request.
    std::map<std::string, s64> seen_;             ///< When each phone read the page last.
};

}  // namespace dc::venue_web
