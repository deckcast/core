// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_web/guest_site.hpp>

#include <deckcast/base/text.hpp>
#include <deckcast/client/slow_key.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <utility>

namespace dc::venue_web {

namespace detail {
// The files of the folder "page". cmake/EmbedFile.cmake makes the arrays.
extern const unsigned char guest_html[];
extern const std::size_t guest_html_size;
extern const unsigned char guest_css[];
extern const std::size_t guest_css_size;
extern const unsigned char guest_js[];
extern const std::size_t guest_js_size;
}  // namespace detail

namespace {

using Json = nlohmann::json;
using server::HttpReply;
using server::HttpRequest;
using venue::GuestAnswer;
using venue::GuestPhone;
using venue::GuestReply;

constexpr std::string_view cookie_name = "dc_guest";
constexpr usize key_bytes = 32;         ///< The random bytes in the key of a phone.
constexpr u64 max_body = 4096;          ///< The largest body of an action.
constexpr usize max_found = 50;         ///< The most songs in the answer of a search.
constexpr usize max_find = 100;         ///< The longest text of a search, in bytes.
constexpr usize max_played = 100;       ///< The most songs in "played tonight".
constexpr usize most_entries = 10'000;  ///< The most phones or addresses in memory.
constexpr s64 shared_ms = 1000;         ///< How long the shared data stays in use.
constexpr s64 on_page_ms = 30'000;      ///< A phone that is silent for this time closed the page.

/// The headers of each reply. The server adds X-Content-Type-Options. The browser runs only the script of this server,
/// and no other site can show the page in a frame.
const net::Fields page_headers{{"Content-Security-Policy",
                                "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
                                "base-uri 'none'; form-action 'none'; frame-ancestors 'none'"},
                               {"Referrer-Policy", "no-referrer"},
                               {"Cache-Control", "no-store"}};

/// Gives the answer as a word for the page.
std::string_view word_of(GuestAnswer answer) noexcept {
    switch (answer) {
        case GuestAnswer::done: return "done";
        case GuestAnswer::voted: return "voted";
        case GuestAnswer::already: return "already";
        case GuestAnswer::closed: return "closed";
        case GuestAnswer::blocked: return "blocked";
        case GuestAnswer::name_needed: return "name_needed";
        case GuestAnswer::bad_name: return "bad_name";
        case GuestAnswer::bad_text: return "bad_text";
        case GuestAnswer::not_in_list: return "not_in_list";
        case GuestAnswer::too_many: return "too_many";
        case GuestAnswer::played_recently: return "played_recently";
        case GuestAnswer::declined: return "declined";
    }
    return "closed";
}

/// Writes JSON. A text of a file tag can have wrong UTF-8, which becomes a replacement character.
HttpReply json_reply(const Json& value) {
    return HttpReply::json(value.dump(-1, ' ', false, Json::error_handler_t::replace));
}

/// Tells if a text has the form of a key.
bool is_key(std::string_view text) noexcept {
    return text.size() == key_bytes * 2 &&
           std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

/// Reads the key of the phone from the cookies. Gives an empty text when there is none, or when its form is wrong.
std::string key_of(const HttpRequest& request) {
    std::string_view rest = request.header("cookie");
    while (!rest.empty()) {
        const usize end = std::min(rest.find(';'), rest.size());
        const std::string_view part = text::trim(rest.substr(0, end));
        rest.remove_prefix(std::min(end + 1, rest.size()));
        if (part.size() > cookie_name.size() && part.starts_with(cookie_name) && part[cookie_name.size()] == '=') {
            const std::string_view key = part.substr(cookie_name.size() + 1);
            return is_key(key) ? std::string(key) : std::string{};
        }
    }
    return {};
}

/// Gives a song that played as JSON.
Json played_json(const PlayedSong& song) {
    return {{"title", song.title}, {"artist", song.artist}, {"by", song.by}, {"at_ms", song.at_ms}};
}

/// Gives the quiz for one phone, or null when there is no quiz now. A phone gets the question only when it opens, and
/// the right answer only when it shows, because a guest can read all that the server sends.
Json quiz_json(const venue::QuizPlan& plan, const venue::QuizTable& table, const std::optional<venue::QuizAnswer>& mine,
               venue::PhoneId phone, s64 now_ms) {
    const venue::QuizQuestion* q = plan.on_screen(now_ms);
    if (q == nullptr) {
        return nullptr;
    }
    const auto round = plan.questions_of(q->round);
    const venue::QuizPhase phase = q->phase(now_ms);
    Json out{{"id", q->id}, {"number", q - round.data() + 1}, {"of", round.size()}, {"mine", nullptr}};
    if (mine) {
        out["mine"] = mine->choice;
    }
    if (phase != venue::QuizPhase::get_ready) {
        out["text"] = q->text;
        out["choices"] = q->choices;
    }
    switch (phase) {
        case venue::QuizPhase::get_ready:
            out["phase"] = "ready";
            out["starts_in_ms"] = q->opens_ms - now_ms;
            break;
        case venue::QuizPhase::open:
            out["phase"] = "open";
            out["left_ms"] = q->closes_ms - now_ms;
            out["time_ms"] = q->closes_ms - q->opens_ms;
            break;
        case venue::QuizPhase::shown:
            out["phase"] = "shown";
            out["right"] = q->right;
            break;
        case venue::QuizPhase::waiting:
        case venue::QuizPhase::time_up: out["phase"] = "time_up"; break;
    }
    const venue::QuizPlace* place = table.of(phone);
    out["players"] = table.places.size();
    out["place"] = place != nullptr ? place->place : 0;
    out["points"] = place != nullptr ? place->points : 0;
    out["gained"] = place != nullptr ? place->gained : 0;
    return out;
}

/// Makes a route that all persons can use.
server::Route open_route(const char* method, std::string_view end, server::Handler handler) {
    server::Route route;
    route.method = method;
    route.pattern = std::string(guest_path).append(end);
    route.handler = std::move(handler);
    route.access = server::Access::open;
    route.max_body = max_body;
    route.headers = page_headers;
    return route;
}

/// Makes a handler that gives one embedded file.
server::Handler file_of(const unsigned char* bytes, std::size_t size, const char* type) {
    return [bytes, size, type](const server::Caller&, const HttpRequest&) {
        HttpReply reply;
        reply.content_type = type;
        reply.body.assign(bytes, bytes + size);
        return reply;
    };
}

/// Reads the clock of the system.
s64 system_now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

/// The body of an action, with the ID in the path.
struct GuestSite::Body {
    Json json;  ///< The object. Empty for DELETE.
    s64 id;     ///< The ID in the path, or 0.

    /// Gives a number of the object, or 0, which is no row.
    [[nodiscard]] s64 number(const char* name) const {
        const auto found = json.find(name);
        return found != json.end() && found->is_number_integer() ? found->get<s64>() : 0;
    }

    /// Gives a text of the object, or an empty text.
    [[nodiscard]] std::string text(const char* name) const {
        const auto found = json.find(name);
        return found != json.end() && found->is_string() ? found->get<std::string>() : std::string{};
    }
};

/// Makes the texts of the two searches.
GuestSite::GuestSite(const Sources& sources, GuestSiteOptions options)
    : from_(sources),
      options_(std::move(options)),
      songs_(sources.songs),
      to_sing_(sources.to_sing),
      venue_(options_.venue) {
    if (!options_.now) {
        options_.now = system_now;
    }
}

/// Each path is below guest_path, so that a program can have other routes.
void GuestSite::add_routes(server::Router& router) {
    router.add(open_route("GET", "", file_of(detail::guest_html, detail::guest_html_size, "text/html; charset=utf-8")))
        .add(open_route("GET", "/guest.css",
                        file_of(detail::guest_css, detail::guest_css_size, "text/css; charset=utf-8")))
        .add(open_route("GET", "/guest.js",
                        file_of(detail::guest_js, detail::guest_js_size, "text/javascript; charset=utf-8")))
        .add(open_route("GET", "/state",
                        [this](const server::Caller&, const HttpRequest& request) { return state(request); }))
        .add(open_route("GET", "/songs",
                        [this](const server::Caller&, const HttpRequest& request) { return find_songs(request); }))
        .add(open_route("POST", "/name", act(&GuestSite::set_name)))
        .add(open_route("POST", "/songs", act(&GuestSite::ask)))
        .add(open_route("POST", "/votes", act(&GuestSite::vote)))
        .add(open_route("POST", "/singing", act(&GuestSite::sign_up)))
        .add(open_route("DELETE", "/singing/{id}", act(&GuestSite::withdraw)))
        .add(open_route("POST", "/messages", act(&GuestSite::send)))
        .add(open_route("POST", "/quiz", act(&GuestSite::answer)));
}

/// Keeps a limited number of songs.
void GuestSite::song_started(PlayedSong song) {
    run_later([this, song = std::move(song)] {
        played_.insert(played_.begin(), song);
        played_.resize(std::min(played_.size(), max_played));
        playing_ = song;
    });
}

/// The song stays in the songs that played.
void GuestSite::song_ended() {
    run_later([this] { playing_.reset(); });
}

/// Reads the shared data again after the change.
void GuestSite::change(std::function<void(venue::GuestDesk&)> change) {
    run_later([this, change = std::move(change)] {
        change(from_.desk);
        shared_.read_ms = 0;
    });
}

/// The song that plays now stays, because it plays in the new night too.
void GuestSite::set_night(venue::NightId night, std::string venue) {
    run_later([this, night, venue = std::move(venue)] {
        venue_ = venue.empty() ? options_.venue : venue;
        if (from_.desk.night() != night) {
            from_.desk.set_night(night);
            played_.clear();
            shared_.read_ms = 0;
        }
    });
}

/// The functions keep their order.
void GuestSite::run_later(std::function<void()> work) {
    const std::lock_guard lock(quick_mutex_);
    waiting_.push_back(std::move(work));
}

/// Takes the functions first, so that a call of run_later() does not wait for them.
std::unique_lock<std::mutex> GuestSite::lock_for_request() {
    std::unique_lock lock(mutex_);
    std::vector<std::function<void()>> waiting;
    {
        const std::lock_guard quick(quick_mutex_);
        waiting.swap(waiting_);
    }
    for (const auto& work : waiting) {
        work();
    }
    return lock;
}

/// Forgets the phones that closed the page.
usize GuestSite::phones_now() {
    const std::lock_guard lock(quick_mutex_);
    const s64 oldest = options_.now() - on_page_ms;
    std::erase_if(seen_, [oldest](const auto& phone) { return phone.second < oldest; });
    return seen_.size();
}

/// The browser does not send the cookie from a different site (SameSite), and a form of a different site cannot send
/// JSON. Thus a different site cannot act for a guest.
server::Handler GuestSite::act(Action action) {
    return [this, action](const server::Caller&, const HttpRequest& request) -> HttpReply {
        Body body{Json::object(), 0};
        if (request.method == "DELETE") {
            const auto id = request.id("id");
            if (!id) {
                return HttpReply::error(id.error());
            }
            body.id = id.value();
        } else {
            if (!request.header("content-type").starts_with("application/json")) {
                return HttpReply::error(415, "not_json", "The body must be JSON.");
            }
            body.json = Json::parse(request.body, nullptr, false);
            if (!body.json.is_object()) {
                return HttpReply::error(400, "not_json", "The body is not a JSON object.");
            }
        }
        // The page reads the state first, and gets its key there. A browser with no cookies cannot do an action.
        const std::string key = key_of(request);
        if (key.empty()) {
            return HttpReply::error(400, "no_key", "The browser sent no key. Permit cookies for this page.");
        }
        const s64 now_ms = options_.now();
        const auto lock = lock_for_request();
        if (from_.desk.night() == 0) {
            return json_reply({{"answer", word_of(GuestAnswer::closed)}, {"id", 0}, {"wait_ms", 0}});
        }
        auto known = from_.desk.find(key);
        if (!known) {
            return HttpReply::error(known.error());
        }
        if (!known.value() && !permits_new_phone(request.address, now_ms)) {
            return json_reply({{"answer", word_of(GuestAnswer::too_many)}, {"wait_ms", options_.window_ms}});
        }
        auto phone = known.value() ? Result<GuestPhone>(*std::move(known).value()) : from_.desk.visit(key);
        if (!phone) {
            return HttpReply::error(phone.error());
        }
        auto reply = (this->*action)(phone.value(), body, now_ms);
        if (!reply) {
            return HttpReply::error(reply.error());
        }
        shared_.read_ms = 0;
        const GuestReply& r = reply.value();
        return json_reply({{"answer", word_of(r.answer)}, {"id", r.id}, {"wait_ms", r.wait_ms}});
    };
}

/// The rules test the name.
Result<GuestReply> GuestSite::set_name(const GuestPhone& phone, const Body& body, s64 /*now_ms*/) {
    return from_.desk.set_name(phone, body.text("name"));
}

/// The rules test the track.
Result<GuestReply> GuestSite::ask(const GuestPhone& phone, const Body& body, s64 now_ms) {
    return from_.desk.songs.ask(phone, body.number("track"), now_ms);
}

/// The rules test the request.
Result<GuestReply> GuestSite::vote(const GuestPhone& phone, const Body& body, s64 now_ms) {
    return from_.desk.songs.vote(phone, body.number("request"), now_ms);
}

/// The rules test the track.
Result<GuestReply> GuestSite::sign_up(const GuestPhone& phone, const Body& body, s64 now_ms) {
    return from_.desk.singing.sign_up(phone, body.number("track"), now_ms);
}

/// The rules test the singer of the song.
Result<GuestReply> GuestSite::withdraw(const GuestPhone& phone, const Body& body, s64 /*now_ms*/) {
    return from_.desk.singing.withdraw(phone, body.id);
}

/// The message waits for the staff.
Result<GuestReply> GuestSite::send(const GuestPhone& phone, const Body& body, s64 now_ms) {
    return from_.desk.messages.send(phone, body.text("text"), now_ms);
}

/// The rules test the question, the choice and the time.
Result<GuestReply> GuestSite::answer(const GuestPhone& phone, const Body& body, s64 now_ms) {
    const auto choice = body.json.find("choice");
    const bool is_number = choice != body.json.end() && choice->is_number_integer();
    return from_.desk.quiz.answer(phone, body.number("question"), is_number ? choice->get<s64>() : -1, now_ms);
}

/// 200 phones read the page again and again, so the lists come from the database once a second for all of them.
Result<void> GuestSite::refresh(s64 now_ms) {
    if (shared_.read_ms != 0 && now_ms - shared_.read_ms < shared_ms && now_ms >= shared_.read_ms) {
        return {};
    }
    auto requests = from_.requests.open_requests();
    if (!requests) {
        return requests.error();
    }
    auto singers = from_.singers.list(from_.desk.night());
    if (!singers) {
        return singers.error();
    }
    auto quiz = from_.quiz.plan(from_.desk.night());
    if (!quiz) {
        return quiz.error();
    }
    venue::QuizTable table;
    if (quiz.value().on_screen(now_ms) != nullptr) {
        auto points = from_.quiz.table(from_.desk.night(), quiz.value());
        if (!points) {
            return points.error();
        }
        table = std::move(points).value();
    }
    shared_ = {now_ms, std::move(requests).value(), std::move(singers).value(), std::move(quiz).value(),
               std::move(table)};
    return {};
}

/// Removes the old times first, so that the map stays small.
bool GuestSite::permits_new_phone(const std::string& address, s64 now_ms) {
    if (new_.size() >= most_entries) {
        std::erase_if(new_, [&](const auto& entry) { return entry.second.back() <= now_ms - options_.window_ms; });
    }
    if (new_.size() >= most_entries && !new_.contains(address)) {
        return false;
    }
    std::vector<s64>& times = new_[address];
    std::erase_if(times, [&](s64 at_ms) { return at_ms <= now_ms - options_.window_ms; });
    if (static_cast<s64>(times.size()) >= options_.new_phones) {
        return false;
    }
    times.push_back(now_ms);
    return true;
}

/// The script of the page cannot read the key (HttpOnly). The cookie stays for one day.
net::Fields GuestSite::key_headers(const std::string& key) const {
    std::string cookie = std::string(cookie_name) + "=" + key + "; Path=" + std::string(guest_path) +
                         "; Max-Age=86400; HttpOnly; SameSite=Strict";
    if (options_.https) {
        cookie += "; Secure";
    }
    return {{"Set-Cookie", std::move(cookie)}};
}

/// A guest sees the number of votes and no names of other guests. A phone that did nothing yet has no row in the
/// database, so that persons who only look cost nothing.
HttpReply GuestSite::state(const HttpRequest& request) {
    std::string key = key_of(request);
    net::Fields headers;
    if (key.empty()) {
        auto made = client::random_hex(key_bytes);
        if (!made) {
            return HttpReply::error(made.error());
        }
        key = std::move(made).value();
        headers = key_headers(key);
    }
    const s64 now_ms = options_.now();
    std::array<char, 8> accent{};
    std::snprintf(accent.data(), accent.size(), "#%06x", static_cast<unsigned>(options_.accent & 0xffffffU));
    {
        const std::lock_guard lock(quick_mutex_);
        if (seen_.size() < most_entries || seen_.contains(key)) {
            seen_[key] = now_ms;
        }
    }

    const auto lock = lock_for_request();
    Json out{{"venue", venue_}, {"accent", accent.data()}};
    if (auto ready = refresh(now_ms); !ready) {
        return HttpReply::error(ready.error());
    }
    auto known = from_.desk.find(key);
    if (!known) {
        return HttpReply::error(known.error());
    }
    std::vector<library::RequestId> votes;
    if (known.value()) {
        auto found = from_.requests.votes_of(key);
        if (!found) {
            return HttpReply::error(found.error());
        }
        votes = std::move(found).value();
    }
    const GuestPhone phone = known.value().value_or(GuestPhone{});
    out["name"] = phone.name;
    out["blocked"] = phone.blocked;
    out["ask_name"] = from_.desk.rules().ask_name;
    for (venue::GuestPart* part : from_.desk.parts()) {
        const venue::GuestHours& hours = part->hours();
        out["parts"][std::string(part->name())] = {{"open", from_.desk.night() != 0 && hours.open_at(now_ms)},
                                                   {"on", hours.on},
                                                   {"opens_ms", hours.opens_ms},
                                                   {"closes_ms", hours.closes_ms}};
    }
    out["now"] = playing_ ? played_json(*playing_) : Json(nullptr);
    out["requests"] = Json::array();
    for (const library::SongRequest& r : shared_.requests) {
        out["requests"].push_back({{"id", r.id},
                                   {"title", r.title},
                                   {"artist", r.artist},
                                   {"votes", r.votes},
                                   {"voted", std::ranges::binary_search(votes, r.id)}});
    }
    out["turns"] = Json::array();
    if (phone.singer != 0) {
        for (const venue::GuestTurn& turn : venue::GuestSinging::turns_of(shared_.singers, phone.singer, now_ms)) {
            out["turns"].push_back({{"id", turn.song},
                                    {"title", turn.title},
                                    {"place", turn.place},
                                    {"wait_ms", turn.wait_ms},
                                    {"in_time", turn.in_time}});
        }
    }
    const venue::QuizQuestion* question =
        from_.desk.quiz.hours().open_at(now_ms) ? shared_.quiz.on_screen(now_ms) : nullptr;
    out["quiz"] = nullptr;
    if (question != nullptr) {
        std::optional<venue::QuizAnswer> mine;
        if (known.value()) {
            auto found = from_.quiz.answer_of(question->id, phone.id);
            if (!found) {
                return HttpReply::error(found.error());
            }
            mine = std::move(found).value();
        }
        out["quiz"] = quiz_json(shared_.quiz, shared_.table, mine, phone.id, now_ms);
    }
    out["played"] = Json::array();
    for (const PlayedSong& song : played_) {
        out["played"].push_back(played_json(song));
    }
    HttpReply reply = json_reply(out);
    reply.headers = std::move(headers);
    return reply;
}

/// The pools do not change, so the search needs no lock.
HttpReply GuestSite::find_songs(const HttpRequest& request) const {
    std::string find;
    bool sing = false;
    for (const auto& [name, value] : request.query_values()) {
        if (name == "find") {
            find = value.substr(0, max_find);
        } else if (name == "part") {
            sing = value == "singing";
        }
    }
    Json songs = Json::array();
    for (const venue::PoolSong* song : (sing ? to_sing_ : songs_).find(find, max_found)) {
        songs.push_back({{"track", song->track}, {"title", song->title}, {"artist", song->artist}});
    }
    return json_reply({{"songs", std::move(songs)}});
}

}  // namespace dc::venue_web
