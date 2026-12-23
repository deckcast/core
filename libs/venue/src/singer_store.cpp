// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/singer_store.hpp>

#include "checks.hpp"

#include <deckcast/db/read_rows.hpp>

#include <string>
#include <utility>
#include <vector>

namespace dc::venue {

namespace {

using db::Batch;
using db::enum_value;
using db::Value;

/// The entity of all the changes.
constexpr std::string_view singers_entity = "singers";

/// The largest change of the key, in semitones.
constexpr s64 max_key_shift = 12;

constexpr std::string_view singer_columns =
    "SELECT id, night_id, singer_name, host_note, list_place, is_held, turns_sung FROM venue_singer ";
constexpr std::string_view song_columns =
    "SELECT id, night_id, singer_id, track_id, title, artist, key_shift, length_ms, list_place, state, app_name, "
    "queued_ms, started_ms, ended_ms FROM venue_song ";
constexpr std::string_view turn_columns =
    "SELECT rule_kind, next_singer_id, tracks_between, track_ms, change_ms, stop_ms FROM venue_turns ";

constexpr const char* no_singer = "The singer is not in the night.";
constexpr const char* no_song = "The song is not in the night.";
constexpr const char* song_plays = "The song plays now. Stop it first.";

/// Reads a singer from a row of singer_columns.
Singer read_singer(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1),      s.column_text(2), s.column_text(3),
            s.column_int(4), s.column_int(5) != 0, s.column_int(6)};
}

/// Reads a song from a row of song_columns.
SingerSong read_song(const db::Statement& s) {
    return {s.column_int(0),   s.column_int(1),  s.column_int(2),  s.column_int(3), s.column_text(4),
            s.column_text(5),  s.column_int(6),  s.column_int(7),  s.column_int(8), db::column_enum<SongState>(s, 9),
            s.column_text(10), s.column_int(11), s.column_int(12), s.column_int(13)};
}

/// Reads the settings of the turns from a row of turn_columns.
TurnSettings read_turns(const db::Statement& s) {
    return {db::column_enum<TurnKind>(s, 0),
            s.column_int(1),
            s.column_int(2),
            s.column_int(3),
            s.column_int(4),
            s.column_int(5)};
}

/// Checks the fields of a singer.
Result<void> check(const Singer& s) {
    if (s.name.empty()) {
        return fail(ErrorCode::invalid_argument, "A singer needs a name.");
    }
    return detail::check_text({s.name, s.note});
}

/// Checks the fields of a song.
Result<void> check(const SingerSong& s) {
    if (s.title.empty()) {
        return fail(ErrorCode::invalid_argument, "A song needs a title.");
    }
    if (s.key_shift < -max_key_shift || s.key_shift > max_key_shift || s.length_ms < 0) {
        return fail(ErrorCode::invalid_argument, "The key or the length of the song is not correct.");
    }
    return detail::check_text({s.title, s.artist});
}

/// Gives the place that puts a row before a different row. The rows are in order. No row is the place after the last
/// one.
template <class Row>
s64 place_before(const std::vector<Row>& rows, const Row* before) {
    if (before != nullptr) {
        return before->place;
    }
    return rows.empty() ? 1 : rows.back().place + 1;
}

/// Moves the rows of a night from a place on by one, and gives this place to one row. The places can then have a gap,
/// which has no effect on the order.
Result<void> take_place(db::Connection& db, std::string_view table, NightId night, s64 id, s64 place) {
    std::string shift = "UPDATE ";
    shift.append(table).append(" SET list_place = list_place + 1 WHERE night_id = ? AND list_place >= ?");
    if (auto ran = db.run(shift, {night, place}); !ran) {
        return ran.error();
    }
    std::string set = "UPDATE ";
    set.append(table).append(" SET list_place = ? WHERE id = ?");
    auto ran = db.run(set, {place, id});
    return ran ? Result<void>{} : Result<void>{ran.error()};
}

}  // namespace

/// Keeps the connection and the change log.
SingerStore::SingerStore(Opened opened) : OpenVenueStore(std::move(opened), singers_entity) {}

/// A night with no row of settings has the default settings.
Result<SingerList> SingerStore::list(NightId night) {
    auto snapshot = begin_snapshot();
    if (!snapshot) {
        return snapshot.error();
    }
    SingerList list;
    list.night = night;
    auto turns = db::read_rows(*db_, turn_columns, "WHERE night_id = ?", {night}, read_turns);
    if (!turns) {
        return turns.error();
    }
    if (!turns.value().empty()) {
        list.settings = turns.value().front();
    }
    auto singers =
        db::read_rows(*db_, singer_columns, "WHERE night_id = ? ORDER BY list_place, id", {night}, read_singer);
    if (!singers) {
        return singers.error();
    }
    list.singers = std::move(singers).value();
    auto songs = db::read_rows(*db_, song_columns, "WHERE night_id = ? ORDER BY list_place, id", {night}, read_song);
    if (!songs) {
        return songs.error();
    }
    list.songs = std::move(songs).value();
    if (snapshot.value()) {
        if (auto done = snapshot.value()->commit(); !done) {
            return done.error();
        }
    }
    return list;
}

/// The lock comes first, so that the list has the last changes of the other program.
Result<void> SingerStore::edit(NightId night, const std::function<Result<void>(const SingerList&)>& change) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked;
    }
    auto now = list(night);
    if (!now) {
        return now.error();
    }
    if (auto done = change(now.value()); !done) {
        return done;
    }
    if (auto logged = night_changed(night); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Tries the UPDATE first, because the row usually exists.
Result<void> SingerStore::write_turns(NightId night, const TurnSettings& t) {
    auto updated = db_->run(
        "UPDATE venue_turns SET rule_kind = ?, next_singer_id = ?, tracks_between = ?, track_ms = ?, change_ms = ?, "
        "stop_ms = ? WHERE night_id = ?",
        {enum_value(t.kind), t.next, t.tracks_between, t.track_ms, t.change_ms, t.stop_ms, night});
    if (!updated) {
        return updated.error();
    }
    if (updated.value() > 0) {
        return {};
    }
    auto added = db_->run(
        "INSERT INTO venue_turns (night_id, rule_kind, next_singer_id, tracks_between, track_ms, change_ms, stop_ms) "
        "VALUES (?, ?, ?, ?, ?, ?, ?)",
        {night, enum_value(t.kind), t.next, t.tracks_between, t.track_ms, t.change_ms, t.stop_ms});
    return added ? Result<void>{} : Result<void>{added.error()};
}

/// Keeps the other settings.
Result<void> SingerStore::write_next(const SingerList& list, SingerId next) {
    if (list.settings.next == next) {
        return {};
    }
    TurnSettings settings = list.settings;
    settings.next = next;
    return write_turns(list.night, settings);
}

/// Checks the next singer against the list.
Result<void> SingerStore::set_turns(NightId night, const TurnSettings& settings) {
    if (settings.tracks_between < 0 || settings.track_ms <= 0 || settings.change_ms < 0 || settings.stop_ms < 0) {
        return fail(ErrorCode::invalid_argument, "A setting of the turns is not correct.");
    }
    return edit(night, [&](const SingerList& list) -> Result<void> {
        if (settings.next != 0 && list.singer(settings.next) == nullptr) {
            return fail(ErrorCode::not_found, no_singer);
        }
        return write_turns(night, settings);
    });
}

/// Reads the new ID before the change log gets its row.
Result<SingerId> SingerStore::add_singer(const Singer& s, SingerId before) {
    if (auto ok = check(s); !ok) {
        return ok.error();
    }
    SingerId id = 0;
    auto added = edit(s.night, [&](const SingerList& list) -> Result<void> {
        const Singer* follower = list.singer(before);
        if (before != 0 && follower == nullptr) {
            return fail(ErrorCode::not_found, no_singer);
        }
        const s64 place = place_before(list.singers, follower);
        auto ran = db_->run(
            "INSERT INTO venue_singer (night_id, singer_name, host_note, list_place, is_held, turns_sung) "
            "VALUES (?, ?, ?, ?, ?, 0)",
            {s.night, s.name, s.note, place, s64{s.held}});
        if (!ran) {
            return ran.error();
        }
        id = db_->last_insert_id();
        return follower != nullptr ? take_place(*db_, "venue_singer", s.night, id, place) : Result<void>{};
    });
    return added ? Result<SingerId>(id) : Result<SingerId>(added.error());
}

/// The place and the number of songs do not change.
Result<void> SingerStore::update_singer(const Singer& s) {
    if (auto ok = check(s); !ok) {
        return ok;
    }
    return change_row(
        s.night, "UPDATE venue_singer SET singer_name = ?, host_note = ?, is_held = ? WHERE id = ? AND night_id = ?",
        {s.name, s.note, s64{s.held}, s.id, s.night}, no_singer);
}

/// With no mark, the first singer is next. The function sets the mark, so that a move does not change whose turn it is.
Result<void> SingerStore::move_singer(NightId night, SingerId singer, SingerId before) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        const Singer* follower = list.singer(before);
        if (list.singer(singer) == nullptr || (before != 0 && follower == nullptr)) {
            return fail(ErrorCode::not_found, no_singer);
        }
        if (list.settings.next == 0) {
            if (auto kept = write_next(list, list.singers.front().id); !kept) {
                return kept;
            }
        }
        return singer != before ? take_place(*db_, "venue_singer", night, singer, place_before(list.singers, follower))
                                : Result<void>{};
    });
}

/// When it is the turn of the singer, the turn goes to the next one.
Result<void> SingerStore::remove_singer(NightId night, SingerId singer) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        if (const SingerSong* playing = list.playing(); playing != nullptr && playing->singer == singer) {
            return fail(ErrorCode::conflict, song_plays);
        }
        if (list.settings.next == singer) {
            if (auto next = write_next(list, list.singer_after(singer)); !next) {
                return next;
            }
        }
        if (auto songs = db_->run("DELETE FROM venue_song WHERE singer_id = ? AND night_id = ?", {singer, night});
            !songs) {
            return songs.error();
        }
        return db::run_one(*db_, "DELETE FROM venue_singer WHERE id = ? AND night_id = ?", {singer, night}, no_singer);
    });
}

/// The places count in all the songs of the night, so the new song is also the last one of the singer.
Result<SongId> SingerStore::add_song(const SingerSong& s) {
    if (auto ok = check(s); !ok) {
        return ok.error();
    }
    SongId id = 0;
    auto added = edit(s.night, [&](const SingerList& list) -> Result<void> {
        if (list.singer(s.singer) == nullptr) {
            return fail(ErrorCode::not_found, no_singer);
        }
        auto ran = db_->run(
            "INSERT INTO venue_song (night_id, singer_id, track_id, title, artist, key_shift, length_ms, list_place, "
            "state, app_name, queued_ms, started_ms, ended_ms) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, '', ?, 0, 0)",
            {s.night, s.singer, s.track, s.title, s.artist, s.key_shift, s.length_ms,
             place_before<SingerSong>(list.songs, nullptr), enum_value(SongState::waiting), s.queued_ms});
        id = ran ? db_->last_insert_id() : 0;
        return ran ? Result<void>{} : Result<void>{ran.error()};
    });
    return added ? Result<SongId>(id) : Result<SongId>(added.error());
}

/// The singer, the place and the state do not change.
Result<void> SingerStore::update_song(const SingerSong& s) {
    if (auto ok = check(s); !ok) {
        return ok;
    }
    return change_row(s.night,
                      "UPDATE venue_song SET track_id = ?, title = ?, artist = ?, key_shift = ?, length_ms = ? "
                      "WHERE id = ? AND night_id = ?",
                      {s.track, s.title, s.artist, s.key_shift, s.length_ms, s.id, s.night}, no_song);
}

/// Refuses the song of a different singer, because its place has no effect on this singer.
Result<void> SingerStore::move_song(NightId night, SongId song, SongId before) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        const SingerSong* moved = list.song(song);
        const SingerSong* follower = list.song(before);
        if (moved == nullptr || (before != 0 && follower == nullptr)) {
            return fail(ErrorCode::not_found, no_song);
        }
        if (follower != nullptr && follower->singer != moved->singer) {
            return fail(ErrorCode::invalid_argument, "The two songs are of different singers.");
        }
        return song != before ? take_place(*db_, "venue_song", night, song, place_before(list.songs, follower))
                              : Result<void>{};
    });
}

/// A song that plays must first stop.
Result<void> SingerStore::remove_song(NightId night, SongId song) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        if (const SingerSong* playing = list.playing(); playing != nullptr && playing->id == song) {
            return fail(ErrorCode::conflict, song_plays);
        }
        return db::run_one(*db_, "DELETE FROM venue_song WHERE id = ? AND night_id = ?", {song, night}, no_song);
    });
}

/// The rule gives the changes, and the store writes them.
Result<void> SingerStore::skip_turn(NightId night, SongId song, s64 now_ms) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        const TurnRule& rule = TurnRule::of(list.settings.kind);
        const auto turns = rule.turns(list, now_ms);
        if (turns.empty() || turns.front().song->id != song) {
            return fail(ErrorCode::conflict, "It is not the turn of this song.");
        }
        const TurnRule::Skip skip = rule.skip(list, *turns.front().song, now_ms);
        if (skip.queued_ms) {
            if (auto ran = db_->run("UPDATE venue_song SET queued_ms = ? WHERE id = ?", {*skip.queued_ms, song});
                !ran) {
                return ran.error();
            }
        }
        return write_next(list, skip.next);
    });
}

/// The lock of the night lets only one of two programs start a song.
Result<void> SingerStore::start_song(NightId night, SongId song, std::string_view app, s64 now_ms) {
    if (app.empty()) {
        return fail(ErrorCode::invalid_argument, "The program needs a name.");
    }
    if (auto ok = detail::check_text({}, app); !ok) {
        return ok;
    }
    return edit(night, [&](const SingerList& list) -> Result<void> {
        const SingerSong* found = list.song(song);
        if (found == nullptr) {
            return fail(ErrorCode::not_found, no_song);
        }
        if (found->state != SongState::waiting || list.playing() != nullptr) {
            return fail(ErrorCode::conflict, "The song does not wait, or a different song plays.");
        }
        const auto turns = TurnRule::of(list.settings.kind).turns(list, now_ms);
        if (!turns.empty() && turns.front().singer->id == found->singer) {
            if (auto next = write_next(list, list.singer_after(found->singer)); !next) {
                return next;
            }
        }
        return db::run_one(*db_, "UPDATE venue_song SET state = ?, app_name = ?, started_ms = ? WHERE id = ?",
                           {enum_value(SongState::playing), std::string(app), now_ms, song}, no_song);
    });
}

/// Refuses a song that a different program plays, or that a person put back.
Result<void> SingerStore::finish_song(NightId night, SongId song, std::string_view app, s64 now_ms) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        const SingerSong* playing = list.playing();
        if (playing == nullptr || playing->id != song || playing->app != app) {
            return fail(ErrorCode::conflict, "The song does not play in this program.");
        }
        if (auto counted = db::run_one(*db_, "UPDATE venue_singer SET turns_sung = turns_sung + 1 WHERE id = ?",
                                       {playing->singer}, no_singer);
            !counted) {
            return counted;
        }
        return db::run_one(*db_, "UPDATE venue_song SET state = ?, ended_ms = ? WHERE id = ?",
                           {enum_value(SongState::sung), now_ms, song}, no_song);
    });
}

/// The song keeps its place and its time of request. When the turn is at the singer after this one, the singer sang in
/// turn and gets the turn back. When it is not, the host took the singer first, and the turn stays where it is.
Result<void> SingerStore::put_back(NightId night, SongId song) {
    return edit(night, [&](const SingerList& list) -> Result<void> {
        const SingerSong* playing = list.playing();
        if (playing == nullptr || playing->id != song) {
            return fail(ErrorCode::conflict, "The song does not play.");
        }
        if (list.settings.next == list.singer_after(playing->singer)) {
            if (auto next = write_next(list, playing->singer); !next) {
                return next;
            }
        }
        return db::run_one(*db_, "UPDATE venue_song SET state = ?, app_name = '', started_ms = 0 WHERE id = ?",
                           {enum_value(SongState::waiting), song}, no_song);
    });
}

}  // namespace dc::venue
