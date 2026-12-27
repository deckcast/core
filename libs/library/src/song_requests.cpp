// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/song_requests.hpp>

#include <deckcast/db/read_rows.hpp>

#include <span>
#include <utility>

#include "request_schema.hpp"

namespace dc::library {

namespace {

using db::enum_value;

constexpr const char* no_list = "The request list does not exist.";
constexpr const char* no_request = "The song request does not exist.";

/// The largest sizes of the texts, in bytes. They are not more than the sizes of the columns in characters.
constexpr usize max_song_text = 500;
constexpr usize max_guest_text = 100;
constexpr usize max_note = 500;

/// The longest time of a limit: one week.
constexpr s64 week_ms = s64{7} * 24 * 3'600'000;

/// The columns of read_request().
constexpr std::string_view request_columns =
    "SELECT id, track_id, title, artist, guest_key, guest_name, guest_note, at_ms, state, changed_ms, vote_count "
    "FROM song_request ";

/// Reads a row of request_columns.
SongRequest read_request(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1),  s.column_text(2),
            s.column_text(3), s.column_text(4), s.column_text(5),
            s.column_text(6), s.column_int(7),  db::column_enum<RequestState>(s, 8),
            s.column_int(9),  s.column_int(10)};
}

/// Reads the first column as a number.
s64 read_number(const db::Statement& s) {
    return s.column_int(0);
}

/// Checks the key of a guest.
Result<void> check_guest(std::string_view guest) {
    if (guest.empty() || guest.size() > max_guest_text) {
        return fail(ErrorCode::invalid_argument, "The key of the guest is empty or too long.");
    }
    return {};
}

/// Checks the fields of a new request.
Result<void> check(const SongRequest& r) {
    if (auto ok = check_guest(r.guest); !ok) {
        return ok;
    }
    if (r.title.empty() || r.track < 0) {
        return fail(ErrorCode::invalid_argument, "A song request needs a song.");
    }
    if (r.title.size() > max_song_text || r.artist.size() > max_song_text || r.name.size() > max_guest_text ||
        r.note.size() > max_note) {
        return fail(ErrorCode::invalid_argument, "A text of the song request is too long.");
    }
    return {};
}

}  // namespace

/// A declined request can come back, because a person can decline it by mistake.
bool can_change(RequestState from, RequestState to) noexcept {
    return from != RequestState::played && from != to;
}

/// The names of the settings are the names of the fields.
void RequestLimits::bind(SettingsMap& map, std::string_view prefix) {
    const std::string start = std::string(prefix) + ".";
    map.bind(start + "songs", songs, {0, 1000})
        .bind(start + "window_ms", window_ms, {0, week_ms})
        .bind(start + "again_ms", again_ms, {0, week_ms});
}

/// An empty connection gives the error of open_tracked().
Result<std::unique_ptr<RequestStore>> RequestStore::open(std::unique_ptr<db::Connection> connection,
                                                         std::string_view list, std::string_view origin) {
    if (!is_valid_app(list)) {
        return fail(ErrorCode::invalid_argument, "The name of the request list is not valid.");
    }
    const auto steps = connection ? detail::request_schema_of(connection->backend()) : std::span<const db::Migration>{};
    auto opened = open_tracked(std::move(connection), request_module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    auto id = find_list(*opened.value().connection, list);
    if (!id) {
        return id.error();
    }
    return std::unique_ptr<RequestStore>(new RequestStore(std::move(opened).value(), id.value()));
}

/// Opens the connection first.
Result<std::unique_ptr<RequestStore>> RequestStore::open(const db::Config& config, std::string_view list,
                                                         std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), list, origin);
}

/// Keeps the ID, because each query uses it.
RequestStore::RequestStore(Opened opened, s64 list) : ChangeTracked(std::move(opened), request_module), list_(list) {}

/// Reads again after an INSERT that fails, because a different program can make the list at the same time.
Result<s64> RequestStore::find_list(db::Connection& connection, std::string_view name) {
    const std::string key(name);
    const auto read = [&] {
        return db::read_row(connection, "SELECT id FROM song_request_list ", "WHERE list_name = ?", {key}, read_number,
                            no_list);
    };
    auto found = read();
    if (found || found.error().code != ErrorCode::not_found) {
        return found;
    }
    auto added = connection.run("INSERT INTO song_request_list (list_name, takes_requests) VALUES (?, 1)", {key});
    found = read();
    return found || added ? found : Result<s64>(added.error());
}

/// When the change writes nothing, the transaction rolls back, so the change log gets no row.
Result<bool> RequestStore::edit(const std::function<Result<bool>()>& change) {
    auto batch = db::Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = db::lock_row(*db_, "song_request_list", list_, no_list); !locked) {
        return locked.error();
    }
    auto wrote = change();
    if (!wrote || !wrote.value()) {
        return wrote;
    }
    if (auto logged = changed("requests", list_, db::ChangeType::update); !logged) {
        return logged.error();
    }
    auto done = batch.value().commit();
    return done ? wrote : Result<bool>(done.error());
}

/// Reads the row of the list.
Result<bool> RequestStore::takes_requests() {
    auto takes = db::read_row(*db_, "SELECT takes_requests FROM song_request_list ", "WHERE id = ?", {list_},
                              read_number, no_list);
    return takes ? Result<bool>(takes.value() != 0) : Result<bool>(takes.error());
}

/// Writes the row of the list.
Result<void> RequestStore::set_takes_requests(bool takes) {
    return logged_one("UPDATE song_request_list SET takes_requests = ? WHERE id = ?", {s64{takes}, list_}, no_list,
                      "requests", list_, db::ChangeType::update);
}

/// A song that is not in the library has no track, so its title and its artist find it.
Result<SongRequest> RequestStore::newest_of(const SongRequest& song) {
    auto rows =
        song.track != 0
            ? db::read_rows(*db_, request_columns, "WHERE list_id = ? AND track_id = ? ORDER BY at_ms, id",
                            {list_, song.track}, read_request)
            : db::read_rows(*db_, request_columns,
                            "WHERE list_id = ? AND track_id = 0 AND title = ? AND artist = ? ORDER BY at_ms, id",
                            {list_, song.title, song.artist}, read_request);
    if (!rows) {
        return rows.error();
    }
    return rows.value().empty() ? SongRequest{} : std::move(rows.value().back());
}

/// The guest can request again when the first request of the last RequestLimits::songs leaves the window.
Result<s64> RequestStore::wait_of(const SongRequest& r, const RequestLimits& limits) {
    if (limits.songs <= 0) {
        return s64{0};
    }
    auto times = db::read_rows(*db_, "SELECT at_ms FROM song_request ",
                               "WHERE list_id = ? AND guest_key = ? AND at_ms > ? ORDER BY at_ms DESC",
                               {list_, r.guest, r.at_ms - limits.window_ms}, read_number);
    if (!times) {
        return times.error();
    }
    const auto songs = static_cast<usize>(limits.songs);
    return times.value().size() < songs ? s64{0} : times.value()[songs - 1] + limits.window_ms - r.at_ms;
}

/// Reads the ID before the next INSERT.
Result<RequestId> RequestStore::insert(const SongRequest& r) {
    auto added = db_->run(
        "INSERT INTO song_request (list_id, track_id, title, artist, guest_key, guest_name, guest_note, at_ms, state, "
        "changed_ms, vote_count) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0)",
        {list_, r.track, r.title, r.artist, r.guest, r.name, r.note, r.at_ms, enum_value(RequestState::waiting),
         r.at_ms});
    if (!added) {
        return added.error();
    }
    const RequestId id = db_->last_insert_id();
    auto voted = add_vote(id, r.guest);
    return voted ? Result<RequestId>(id) : Result<RequestId>(voted.error());
}

/// Looks for the vote first, because an INSERT that fails stops the transaction on PostgreSQL.
Result<bool> RequestStore::add_vote(RequestId id, std::string_view guest) {
    const std::string key(guest);
    auto votes = db::read_rows(*db_, "SELECT request_id FROM song_request_vote ",
                               "WHERE request_id = ? AND guest_key = ?", {id, key}, read_number);
    if (!votes) {
        return votes.error();
    }
    if (!votes.value().empty()) {
        return false;
    }
    if (auto added = db_->run("INSERT INTO song_request_vote (request_id, guest_key) VALUES (?, ?)", {id, key});
        !added) {
        return added.error();
    }
    auto counted =
        db::run_one(*db_, "UPDATE song_request SET vote_count = vote_count + 1 WHERE id = ?", {id}, no_request);
    return counted ? Result<bool>(true) : Result<bool>(counted.error());
}

/// Tests the song before the guest, so that a guest who must wait can still vote.
Result<RequestReply> RequestStore::request(const SongRequest& r, const RequestLimits& limits) {
    if (auto ok = check(r); !ok) {
        return ok.error();
    }
    RequestReply reply;
    auto done = edit([&]() -> Result<bool> {
        auto takes = takes_requests();
        if (!takes || !takes.value()) {
            reply.answer = RequestAnswer::closed;
            return takes;
        }
        auto same = newest_of(r);
        if (!same) {
            return same.error();
        }
        const SongRequest& earlier = same.value();
        if (earlier.id != 0 && is_open(earlier.state)) {
            auto voted = add_vote(earlier.id, r.guest);
            reply = {voted && voted.value() ? RequestAnswer::voted : RequestAnswer::already, earlier.id};
            return voted;
        }
        if (const s64 wait = earlier.changed_ms + limits.again_ms - r.at_ms; earlier.id != 0 && wait > 0) {
            const bool played = earlier.state == RequestState::played;
            reply = {played ? RequestAnswer::played_recently : RequestAnswer::declined, 0, wait};
            return false;
        }
        auto wait = wait_of(r, limits);
        if (!wait) {
            return wait.error();
        }
        if (wait.value() > 0) {
            reply = {RequestAnswer::too_many, 0, wait.value()};
            return false;
        }
        auto id = insert(r);
        if (!id) {
            return id.error();
        }
        reply.id = id.value();
        return true;
    });
    return done ? Result<RequestReply>(reply) : Result<RequestReply>(done.error());
}

/// The lock keeps the request open between the check and the vote.
Result<bool> RequestStore::vote(RequestId id, std::string_view guest) {
    if (auto ok = check_guest(guest); !ok) {
        return ok.error();
    }
    return edit([&]() -> Result<bool> {
        auto takes = takes_requests();
        if (!takes) {
            return takes;
        }
        auto found = find(id);
        if (!found) {
            return found.error();
        }
        if (!takes.value() || !is_open(found.value().state)) {
            return fail(ErrorCode::conflict, "The song request takes no votes now.");
        }
        return add_vote(id, guest);
    });
}

/// The DELETE also finds out if the guest voted.
Result<bool> RequestStore::take_back_vote(RequestId id, std::string_view guest) {
    return edit([&]() -> Result<bool> {
        if (auto found = find(id); !found) {
            return found.error();
        }
        auto removed =
            db_->run("DELETE FROM song_request_vote WHERE request_id = ? AND guest_key = ?", {id, std::string(guest)});
        if (!removed) {
            return removed.error();
        }
        if (removed.value() == 0) {
            return false;
        }
        auto counted =
            db::run_one(*db_, "UPDATE song_request SET vote_count = vote_count - 1 WHERE id = ?", {id}, no_request);
        return counted ? Result<bool>(true) : Result<bool>(counted.error());
    });
}

/// Joins the votes with their requests, because a guest can have votes in other lists.
Result<std::vector<RequestId>> RequestStore::votes_of(std::string_view guest) {
    return db::read_rows(*db_, "SELECT r.id FROM song_request_vote v JOIN song_request r ON r.id = v.request_id ",
                         "WHERE v.guest_key = ? AND r.list_id = ? AND r.state IN (0, 1) ORDER BY r.id",
                         {std::string(guest), list_}, read_number);
}

/// The states 0 and 1 are the open states (see is_open()).
Result<std::vector<SongRequest>> RequestStore::open_requests() {
    return db::read_rows(*db_, request_columns,
                         "WHERE list_id = ? AND state IN (0, 1) ORDER BY vote_count DESC, at_ms, id", {list_},
                         read_request);
}

/// The index of the time gives the order.
Result<std::vector<SongRequest>> RequestStore::requests_since(s64 at_ms) {
    return db::read_rows(*db_, request_columns, "WHERE list_id = ? AND at_ms >= ? ORDER BY at_ms, id", {list_, at_ms},
                         read_request);
}

/// A request of a different list gives not_found.
Result<SongRequest> RequestStore::find(RequestId id) {
    return db::read_row(*db_, request_columns, "WHERE id = ? AND list_id = ?", {id, list_}, read_request, no_request);
}

/// The caller reads the request first, so the row exists.
Result<bool> RequestStore::write_state(RequestId id, RequestState state, s64 now_ms) {
    auto written = db::run_one(*db_, "UPDATE song_request SET state = ?, changed_ms = ? WHERE id = ?",
                               {enum_value(state), now_ms, id}, no_request);
    return written ? Result<bool>(true) : Result<bool>(written.error());
}

/// The lock keeps the state between the check and the change.
Result<void> RequestStore::set_state(RequestId id, RequestState state, s64 now_ms) {
    auto done = edit([&]() -> Result<bool> {
        auto found = find(id);
        if (!found) {
            return found.error();
        }
        if (!can_change(found.value().state, state)) {
            return fail(ErrorCode::conflict, "The song request has a different state now.");
        }
        return write_state(id, state, now_ms);
    });
    return done ? Result<void>{} : Result<void>{done.error()};
}

/// A track has at most one open request, because a second request is a vote.
Result<bool> RequestStore::track_played(TrackId track, s64 now_ms) {
    if (track == 0) {
        return false;
    }
    return edit([&]() -> Result<bool> {
        SongRequest song;
        song.track = track;
        auto newest = newest_of(song);
        if (!newest) {
            return newest.error();
        }
        const SongRequest& r = newest.value();
        return r.id != 0 && is_open(r.state) ? write_state(r.id, RequestState::played, now_ms) : Result<bool>(false);
    });
}

/// The foreign key removes the votes.
Result<s64> RequestStore::remove_before(s64 at_ms) {
    s64 count = 0;
    auto done = edit([&]() -> Result<bool> {
        auto removed = db_->run("DELETE FROM song_request WHERE list_id = ? AND at_ms < ?", {list_, at_ms});
        if (!removed) {
            return removed.error();
        }
        count = removed.value();
        return count > 0;
    });
    return done ? Result<s64>(count) : Result<s64>(done.error());
}

/// Corrects the numbers of votes before it removes the votes.
Result<s64> RequestStore::remove_guest(std::string_view guest) {
    if (auto ok = check_guest(guest); !ok) {
        return ok.error();
    }
    const std::string key(guest);
    s64 count = 0;
    auto done = edit([&]() -> Result<bool> {
        auto removed = db_->run("DELETE FROM song_request WHERE list_id = ? AND guest_key = ?", {list_, key});
        if (!removed) {
            return removed.error();
        }
        count = removed.value();
        auto counted = db_->run(
            "UPDATE song_request SET vote_count = vote_count - 1 WHERE list_id = ? AND id IN "
            "(SELECT request_id FROM song_request_vote WHERE guest_key = ?)",
            {list_, key});
        if (!counted) {
            return counted.error();
        }
        auto votes = db_->run(
            "DELETE FROM song_request_vote WHERE guest_key = ? AND request_id IN "
            "(SELECT id FROM song_request WHERE list_id = ?)",
            {key, list_});
        if (!votes) {
            return votes.error();
        }
        return count > 0 || votes.value() > 0;
    });
    return done ? Result<s64>(count) : Result<s64>(done.error());
}

}  // namespace dc::library
