// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/library.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/migrate.hpp>
#include <deckcast/tags/tags.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>

#include <deckcast/library/track_match.hpp>
#include "schema.hpp"

#include <map>

namespace dc::library {

/// Uses the rules of the module names of dc_db.
bool is_valid_app(std::string_view app) noexcept {
    return db::is_valid_module(app);
}

namespace {

using db::Value;

/// The columns of the track table after id, in the order of track_values().
constexpr std::string_view track_columns =
    "path, file_size, file_mtime, title, artist, album, album_artist, genre, composer, comment, "
    "track_grouping, label, isrc, catalog_number, barcode, musical_key, release_date, track_number, "
    "track_total, disc_number, disc_total, bpm, replay_gain_track, replay_gain_album, length_ms, "
    "bitrate_kbps, sample_rate, channels, bits_per_sample, rating, color, date_added_ms";

/// The number of columns in track_columns.
constexpr int track_column_count = 32;

/// Gives the time now in milliseconds since 1970.
s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Gives the path in the form that the library stores: normal, with "/" separators, in UTF-8.
std::string path_key(const std::filesystem::path& path) {
    const std::u8string utf8 = path.lexically_normal().generic_u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

/// Converts a stored path back to a path.
std::filesystem::path path_from_key(const std::string& key) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(key.data()), key.size()));
}

/// Converts an optional integer to a Value. No value gives NULL.
template <class T>
Value optional_value(const std::optional<T>& v) {
    if (!v) {
        return nullptr;
    }
    if constexpr (std::is_floating_point_v<T>) {
        return static_cast<f64>(*v);
    } else {
        return static_cast<s64>(*v);
    }
}

/// Gives the values of a track in the order of track_columns.
std::vector<Value> track_values(const Track& t) {
    return {
        path_key(t.path),
        s64{t.file_size},
        s64{t.file_mtime},
        t.title,
        t.artist,
        t.album,
        t.album_artist,
        t.genre,
        t.composer,
        t.comment,
        t.grouping,
        t.label,
        t.isrc,
        t.catalog_number,
        t.barcode,
        t.key,
        t.date,
        optional_value(t.track_number),
        optional_value(t.track_total),
        optional_value(t.disc_number),
        optional_value(t.disc_total),
        optional_value(t.bpm),
        optional_value(t.replay_gain_track),
        optional_value(t.replay_gain_album),
        s64{t.length_ms},
        s64{t.bitrate_kbps},
        s64{t.sample_rate},
        s64{t.channels},
        s64{t.bits_per_sample},
        s64{t.rating},
        optional_value(t.color),
        s64{t.date_added_ms},
    };
}

/// Reads an optional integer column.
std::optional<int> optional_int(const db::Statement& s, int column) {
    if (s.is_null(column)) {
        return std::nullopt;
    }
    return static_cast<int>(s.column_int(column));
}

/// Reads an optional real column.
std::optional<f64> optional_double(const db::Statement& s, int column) {
    if (s.is_null(column)) {
        return std::nullopt;
    }
    return s.column_double(column);
}

/// Reads a track from a row of "SELECT id, <track_columns>".
Track read_track(const db::Statement& s) {
    Track t;
    int c = 0;
    t.id = s.column_int(c++);
    t.path = path_from_key(s.column_text(c++));
    t.file_size = s.column_int(c++);
    t.file_mtime = s.column_int(c++);
    t.title = s.column_text(c++);
    t.artist = s.column_text(c++);
    t.album = s.column_text(c++);
    t.album_artist = s.column_text(c++);
    t.genre = s.column_text(c++);
    t.composer = s.column_text(c++);
    t.comment = s.column_text(c++);
    t.grouping = s.column_text(c++);
    t.label = s.column_text(c++);
    t.isrc = s.column_text(c++);
    t.catalog_number = s.column_text(c++);
    t.barcode = s.column_text(c++);
    t.key = s.column_text(c++);
    t.date = s.column_text(c++);
    t.track_number = optional_int(s, c++);
    t.track_total = optional_int(s, c++);
    t.disc_number = optional_int(s, c++);
    t.disc_total = optional_int(s, c++);
    t.bpm = optional_double(s, c++);
    t.replay_gain_track = optional_double(s, c++);
    t.replay_gain_album = optional_double(s, c++);
    t.length_ms = s.column_int(c++);
    t.bitrate_kbps = static_cast<int>(s.column_int(c++));
    t.sample_rate = static_cast<int>(s.column_int(c++));
    t.channels = static_cast<int>(s.column_int(c++));
    t.bits_per_sample = static_cast<int>(s.column_int(c++));
    t.rating = static_cast<int>(s.column_int(c++));
    if (!s.is_null(c)) {
        t.color = static_cast<u32>(s.column_int(c));
    }
    ++c;
    t.date_added_ms = s.column_int(c++);
    return t;
}

/// A transaction that starts only when none is open, so that library functions can run inside a
/// transaction of the caller.
class Batch {
public:
    /// Starts a transaction when the connection has none.
    [[nodiscard]] static Result<Batch> begin(db::Connection& db) {
        if (db.in_transaction()) {
            return Batch(std::nullopt);
        }
        auto t = db::Transaction::begin(db);
        if (!t) {
            return t.error();
        }
        return Batch(std::move(t).value());
    }

    /// Commits the transaction that this Batch started. Does nothing when the caller owns the transaction.
    [[nodiscard]] Result<void> commit() {
        if (transaction_) {
            return transaction_->commit();
        }
        return {};
    }

private:
    /// Keeps the transaction, or no value.
    explicit Batch(std::optional<db::Transaction> t) : transaction_(std::move(t)) {}

    std::optional<db::Transaction> transaction_;
};

/// Runs a statement that gives no rows and checks that it changed one row. Zero changes give
/// ErrorCode::not_found with the message.
Result<void> run_one(db::Connection& db, std::string_view sql, std::initializer_list<Value> values,
                     const char* not_found) {
    auto changed = db.run(sql, values);
    if (!changed) {
        return changed.error();
    }
    if (changed.value() == 0) {
        return Error{ErrorCode::not_found, not_found};
    }
    return {};
}

/// Gives the integers of the first column of a query.
Result<std::vector<s64>> query_ids(db::Connection& db, std::string_view sql, std::initializer_list<Value> values) {
    auto statement = db.prepare(sql);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    if (auto bound = s.bind_all(std::span<const Value>(values.begin(), values.size())); !bound) {
        return bound.error();
    }
    std::vector<s64> ids;
    for (;;) {
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        if (!row.value()) {
            return ids;
        }
        ids.push_back(s.column_int(0));
    }
}

/// Writes the positions 0, 1, 2 and so on to the entries of a playlist, in the order of the vector.
Result<void> write_entry_positions(db::Connection& db, const std::vector<s64>& entries) {
    auto update = db.prepare("UPDATE playlist_entry SET sort_order = ? WHERE id = ?");
    if (!update) {
        return update.error();
    }
    db::Statement& s = *update.value();
    for (usize i = 0; i < entries.size(); ++i) {
        const Value values[] = {static_cast<s64>(i), entries[i]};
        if (auto bound = s.bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = s.step(); !ran) {
            return ran.error();
        }
        if (auto reset = s.reset(); !reset) {
            return reset;
        }
    }
    return {};
}

/// Gives the entry IDs of a playlist in order, after a check that the playlist exists and is not a folder.
Result<std::vector<s64>> playlist_entries(db::Connection& db, PlaylistId id) {
    auto kind = db.query("SELECT is_folder FROM playlist WHERE id = ?", {id});
    if (!kind) {
        return kind.error();
    }
    if (kind.value().rows.empty()) {
        return Error{ErrorCode::not_found, "The playlist does not exist."};
    }
    if (std::get<s64>(kind.value().rows[0][0]) != 0) {
        return Error{ErrorCode::invalid_argument, "A playlist folder holds no tracks."};
    }
    return query_ids(db, "SELECT id FROM playlist_entry WHERE playlist_id = ? ORDER BY sort_order, id", {id});
}

/// Makes the full-text query: each word in quotes, with "*" for a prefix match, all words required.
/// Words with no letter or digit are dropped, because FTS5 gives an error for an empty phrase.
std::string fts_query(std::string_view text) {
    std::string out;
    usize i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0) {
            ++i;
        }
        const usize start = i;
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) == 0) {
            ++i;
        }
        const std::string_view word = text.substr(start, i - start);
        const bool has_text = std::any_of(word.begin(), word.end(), [](char ch) {
            const auto u = static_cast<unsigned char>(ch);
            return u >= 0x80 || std::isalnum(u) != 0;
        });
        if (!has_text) {
            continue;
        }
        if (!out.empty()) {
            out += ' ';
        }
        out += '"';
        for (const char ch : word) {
            out += ch;
            if (ch == '"') {
                out += '"';
            }
        }
        out += "\"*";
    }
    return out;
}

/// Gives the clause that limits a query to "?" rows. It comes after ORDER BY.
std::string_view limit_clause(db::Backend backend) noexcept {
    switch (backend) {
        case db::Backend::sqlite:
        case db::Backend::mysql: return " LIMIT ?";
        default: return " OFFSET 0 ROWS FETCH NEXT ? ROWS ONLY";
    }
}

/// The columns that search() looks in.
constexpr std::string_view search_columns[] = {"title",    "artist", "album",   "album_artist",   "genre",
                                               "composer", "label",  "comment", "track_grouping", "musical_key"};

/// Splits the text into words at white space.
std::vector<std::string_view> words_of(std::string_view text) {
    std::vector<std::string_view> words;
    usize i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0) {
            ++i;
        }
        const usize start = i;
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) == 0) {
            ++i;
        }
        if (i > start) {
            words.push_back(text.substr(start, i - start));
        }
    }
    return words;
}

/// Makes a LIKE pattern that finds the word anywhere. "\" escapes the wildcards "%" and "_", and "["
/// for SQL Server.
std::string like_pattern(std::string_view word) {
    std::string out = "%";
    for (const char c : word) {
        if (c == '%' || c == '_' || c == '[' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    out += '%';
    return out;
}

/// Makes the search query of a server back end: each word must occur in one of the search columns.
/// PostgreSQL uses ILIKE, Firebird CONTAINING, and MySQL and SQL Server LIKE with their
/// case-insensitive collations.
std::string server_search_sql(db::Backend backend, usize word_count) {
    std::string sql = "SELECT id FROM track WHERE ";
    for (usize w = 0; w < word_count; ++w) {
        if (w > 0) {
            sql += " AND ";
        }
        sql += '(';
        bool first = true;
        for (const std::string_view column : search_columns) {
            if (!first) {
                sql += " OR ";
            }
            first = false;
            sql += column;
            switch (backend) {
                case db::Backend::postgresql: sql += " ILIKE ? ESCAPE '\\'"; break;
                case db::Backend::firebird: sql += " CONTAINING ?"; break;
                default: sql += " LIKE ? ESCAPE '\\'"; break;
            }
        }
        sql += ')';
    }
    sql += " ORDER BY artist, title, id";
    sql += limit_clause(backend);
    return sql;
}

/// Gives the IDs of a tree of rows in a table with a parent_id column: the row and all rows below
/// it, the deepest first.
Result<std::vector<s64>> tree_of(db::Connection& db, std::string_view table, s64 id) {
    const std::string sql = "SELECT id FROM " + std::string(table) + " WHERE parent_id = ?";
    std::vector<s64> order{id};
    for (usize i = 0; i < order.size(); ++i) {
        auto children = query_ids(db, sql, {order[i]});
        if (!children) {
            return children.error();
        }
        // A loop of push_back, because GCC 13 at -O3 gives a false stringop-overflow warning
        // for vector::insert with a range.
        for (const s64 child : children.value()) {
            order.push_back(child);
        }
    }
    std::reverse(order.begin(), order.end());
    return order;
}

/// Removes a row and all rows below it, the deepest first. SQL Server cannot cascade a delete
/// through a key that refers to its own table, so the library does it on all back ends.
Result<void> remove_tree(db::Connection& db, std::string_view table, s64 id, const char* not_found) {
    auto batch = Batch::begin(db);
    if (!batch) {
        return batch.error();
    }
    auto tree = tree_of(db, table, id);
    if (!tree) {
        return tree.error();
    }
    const std::string sql = "DELETE FROM " + std::string(table) + " WHERE id = ?";
    for (const s64 row : tree.value()) {
        const char* message = row == id ? not_found : "A row below was removed during the delete.";
        if (auto removed = run_one(db, sql, {row}, message); !removed) {
            return removed;
        }
    }
    return batch.value().commit();
}

/// Copies the tags and audio properties that dc_tags read into a track.
void apply_file_tags(Track& t, const tags::FileTags& file) {
    const tags::TrackTags& g = file.tags;
    t.title = g.title;
    t.artist = g.artist;
    t.album = g.album;
    t.album_artist = g.album_artist;
    t.genre = g.genre;
    t.composer = g.composer;
    t.comment = g.comment;
    t.grouping = g.grouping;
    t.label = g.label;
    t.isrc = g.isrc;
    t.catalog_number = g.catalog_number;
    t.barcode = g.barcode;
    t.key = g.key;
    t.date = g.date;
    t.track_number = g.track_number;
    t.track_total = g.track_total;
    t.disc_number = g.disc_number;
    t.disc_total = g.disc_total;
    t.bpm = g.bpm;
    t.replay_gain_track = g.replay_gain_track_gain;
    t.replay_gain_album = g.replay_gain_album_gain;
    t.length_ms = file.properties.length_ms;
    t.bitrate_kbps = file.properties.bitrate_kbps;
    t.sample_rate = file.properties.sample_rate;
    t.channels = file.properties.channels;
    t.bits_per_sample = file.properties.bits_per_sample;
}

/// Gives the INSERT statement for all the track columns.
const std::string& insert_track_sql() {
    static const std::string sql = [] {
        std::string out = "INSERT INTO track (";
        out += track_columns;
        out += ") VALUES (?";
        for (int i = 1; i < track_column_count; ++i) {
            out += ", ?";
        }
        out += ")";
        return out;
    }();
    return sql;
}

/// Gives the UPDATE statement for all the track columns, with the ID as the last parameter.
const std::string& update_track_sql() {
    static const std::string sql = [] {
        std::string out = "UPDATE track SET ";
        std::string_view columns = track_columns;
        bool first = true;
        while (!columns.empty()) {
            const auto comma = columns.find(',');
            std::string_view name = columns.substr(0, comma);
            while (!name.empty() && name.front() == ' ') {
                name.remove_prefix(1);
            }
            if (!first) {
                out += ", ";
            }
            out += name;
            out += " = ?";
            first = false;
            columns = comma == std::string_view::npos ? std::string_view() : columns.substr(comma + 1);
        }
        out += " WHERE id = ?";
        return out;
    }();
    return sql;
}

/// Resets a kept statement when the scope ends, so that it does not hold a read lock and is ready
/// for the next use.
class ResetOnExit {
public:
    /// Keeps the statement.
    explicit ResetOnExit(db::Statement& s) noexcept : s_(s) {}

    /// Resets the statement. A failure here was already reported by step().
    ~ResetOnExit() { (void)s_.reset(); }

    ResetOnExit(const ResetOnExit&) = delete;
    ResetOnExit& operator=(const ResetOnExit&) = delete;

private:
    db::Statement& s_;
};

/// Prepares the statement in the slot on its first use, and then gives the same statement again.
Result<db::Statement*> kept(db::Connection& db, std::unique_ptr<db::Statement>& slot, std::string_view sql) {
    if (!slot) {
        auto prepared = db.prepare(sql);
        if (!prepared) {
            return prepared.error();
        }
        slot = std::move(prepared).value();
    }
    return slot.get();
}

/// Checks that the track exists. Gives ErrorCode::not_found when it does not.
Result<void> require_track(db::Connection& db, TrackId id) {
    auto rows = db.query("SELECT 1 FROM track WHERE id = ?", {id});
    if (!rows) {
        return rows.error();
    }
    if (rows.value().rows.empty()) {
        return Error{ErrorCode::not_found, "The track is not in the library."};
    }
    return {};
}

/// Gives a double value, or 0.0 for NULL. Integers are converted.
f64 as_double(const Value& value) noexcept {
    if (const auto* d = std::get_if<f64>(&value)) {
        return *d;
    }
    if (const auto* i = std::get_if<s64>(&value)) {
        return static_cast<f64>(*i);
    }
    return 0.0;
}

}  // namespace

/// The kept statements. Each one is prepared on its first use.
struct Library::Statements {
    std::unique_ptr<db::Statement> insert_track;   ///< insert_track_sql().
    std::unique_ptr<db::Statement> update_track;   ///< update_track_sql().
    std::unique_ptr<db::Statement> track_by_id;    ///< SELECT of a track by ID.
    std::unique_ptr<db::Statement> track_by_path;  ///< SELECT of a track by path.
    std::unique_ptr<db::Statement> bump_stats;     ///< bump_stats_sql.
    std::unique_ptr<db::Statement> insert_stats;   ///< insert_stats_sql.
    std::unique_ptr<db::Statement> play_snapshot;  ///< play_snapshot_sql.
    std::unique_ptr<db::Statement> insert_play;    ///< insert_play_sql.
    std::unique_ptr<db::Statement> read_stats;     ///< read_stats_sql.
};

/// Opens the connection, then uses it.
Result<std::unique_ptr<Library>> Library::open(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), origin);
}

/// Runs the migrations of the module "library" and opens the change log. A database of an older
/// program has its version in dc_schema_version: the module starts from that version.
Result<std::unique_ptr<Library>> Library::open(std::unique_ptr<db::Connection> connection, std::string_view origin) {
    if (!connection) {
        return Error{ErrorCode::invalid_argument, "The library needs an open connection."};
    }
    if (auto migrated =
            db::migrate(*connection, module, detail::schema_of(connection->backend()), db::LegacyVersion::adopt);
        !migrated) {
        return migrated.error();
    }
    auto log = db::ChangeLog::open(*connection, origin);
    if (!log) {
        return log.error();
    }
    auto changes = std::make_unique<db::ChangeLog>(std::move(log).value());
    return std::unique_ptr<Library>(new Library(std::move(connection), std::move(changes)));
}

/// Keeps the connection and the change log, and makes the empty statement cache.
Library::Library(std::unique_ptr<db::Connection> db, std::unique_ptr<db::ChangeLog> changes)
    : db_(std::move(db)), changes_(std::move(changes)), statements_(std::make_unique<Statements>()) {}

/// Records a change of a row of the library in the change log.
Result<void> Library::changed(std::string_view entity, s64 id, db::ChangeType type) {
    return changes_->record(module, entity, id, type);
}

/// Runs a statement that must change one row, and records the change, in one transaction.
Result<void> Library::logged_one(std::string_view sql, std::initializer_list<db::Value> values, const char* not_found,
                                 std::string_view entity, s64 id, db::ChangeType type) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = run_one(*db_, sql, values, not_found); !ran) {
        return ran;
    }
    if (auto logged = changed(entity, id, type); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Removes a playlist or crate and the rows below it, and records the removal of the top row, in
/// one transaction. A reader reads the tree again.
Result<void> Library::logged_tree(std::string_view table, s64 id, const char* not_found) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto removed = remove_tree(*db_, table, id, not_found); !removed) {
        return removed;
    }
    if (auto logged = changed(table, id, db::ChangeType::remove); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// The connection closes with the unique_ptr.
Library::~Library() = default;

/// Inserts all the columns. A zero date_added_ms becomes now.
Result<TrackId> Library::add_track(const Track& track) {
    Track t = track;
    if (t.date_added_ms == 0) {
        t.date_added_ms = now_ms();
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto statement = kept(*db_, statements_->insert_track, insert_track_sql());
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    const ResetOnExit reset(s);
    if (auto bound = s.bind_all(track_values(t)); !bound) {
        return bound.error();
    }
    if (auto ran = s.step(); !ran) {
        return ran.error();
    }
    const TrackId id = db_->last_insert_id();
    if (auto logged = changed("track", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates all the columns of the row with the ID.
Result<void> Library::update_track(const Track& track) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto statement = kept(*db_, statements_->update_track, update_track_sql());
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    const ResetOnExit reset(s);
    auto values = track_values(track);
    values.emplace_back(s64{track.id});
    if (auto bound = s.bind_all(values); !bound) {
        return bound;
    }
    if (auto ran = s.step(); !ran) {
        return ran.error();
    }
    if (db_->changes() == 0) {
        return Error{ErrorCode::not_found, "The track is not in the library."};
    }
    if (auto logged = changed("track", track.id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Deletes the row. The foreign keys remove the entries in playlists, crates and history.
Result<void> Library::remove_track(TrackId id) {
    return logged_one("DELETE FROM track WHERE id = ?", {id}, "The track is not in the library.", "track", id,
                      db::ChangeType::remove);
}

/// Selects the row with the ID.
Result<std::optional<Track>> Library::find_track(TrackId id) {
    static const std::string sql = "SELECT id, " + std::string(track_columns) + " FROM track WHERE id = ?";
    return find_one(statements_->track_by_id, sql, id);
}

/// Selects the row with the stored form of the path.
Result<std::optional<Track>> Library::find_track_by_path(const std::filesystem::path& path) {
    static const std::string sql = "SELECT id, " + std::string(track_columns) + " FROM track WHERE path = ?";
    return find_one(statements_->track_by_path, sql, path_key(path));
}

/// Binds the value to the kept statement and reads the first row, if there is one.
Result<std::optional<Track>> Library::find_one(std::unique_ptr<db::Statement>& slot, std::string_view sql,
                                               const db::Value& value) {
    auto statement = kept(*db_, slot, sql);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    const ResetOnExit reset(s);
    if (auto bound = s.bind(1, value); !bound) {
        return bound.error();
    }
    auto row = s.step();
    if (!row) {
        return row.error();
    }
    if (!row.value()) {
        return std::optional<Track>();
    }
    return std::optional<Track>(read_track(s));
}

/// Counts the rows.
Result<s64> Library::track_count() {
    auto rows = db_->query("SELECT COUNT(*) FROM track");
    if (!rows) {
        return rows.error();
    }
    return std::get<s64>(rows.value().rows[0][0]);
}

/// Selects all IDs.
Result<std::vector<TrackId>> Library::track_ids() {
    return query_ids(*db_, "SELECT id FROM track ORDER BY id", {});
}

/// Compares the size and time of the file with the stored values, and reads the tags only when they
/// differ or the file is new.
Result<ScanResult> Library::scan_file(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Error{ErrorCode::not_found, "Cannot read the file: " + path_key(path)};
    }
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return Error{ErrorCode::io, "Cannot read the time of the file: " + path_key(path)};
    }
    const auto mtime = std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();

    auto existing = find_track_by_path(path);
    if (!existing) {
        return existing.error();
    }
    if (existing.value() && existing.value()->file_size == static_cast<s64>(size) &&
        existing.value()->file_mtime == mtime) {
        return ScanResult{existing.value()->id, false, false};
    }

    auto file = tags::read_file(path);
    if (!file) {
        return file.error();
    }
    Track t = existing.value().value_or(Track{});
    t.path = path;
    t.file_size = static_cast<s64>(size);
    t.file_mtime = mtime;
    apply_file_tags(t, file.value());

    if (existing.value()) {
        if (auto updated = update_track(t); !updated) {
            return updated.error();
        }
        return ScanResult{t.id, false, true};
    }
    auto id = add_track(t);
    if (!id) {
        return id.error();
    }
    return ScanResult{id.value(), true, false};
}

namespace {

/// Adds 1 to the play count of a track in one program, and moves its last play forward.
constexpr std::string_view bump_stats_sql =
    "UPDATE play_stats SET play_count = play_count + 1, last_played_ms = CASE WHEN last_played_ms IS NULL OR "
    "last_played_ms < ? THEN ? ELSE last_played_ms END WHERE track_id = ? AND app = ?";

/// Adds the first play of a track in one program.
constexpr std::string_view insert_stats_sql =
    "INSERT INTO play_stats (track_id, app, play_count, last_played_ms) VALUES (?, ?, 1, ?)";

/// Reads the tags of a track for the snapshot in the play log.
constexpr std::string_view play_snapshot_sql = "SELECT title, artist, album FROM track WHERE id = ?";

/// Adds one row to the play log.
constexpr std::string_view insert_play_sql =
    "INSERT INTO play_log (app, track_id, played_at_ms, source, title, artist, album) VALUES (?, ?, ?, ?, ?, ?, ?)";

/// Reads the play statistics of a track in one program.
constexpr std::string_view read_stats_sql =
    "SELECT play_count, last_played_ms FROM play_stats WHERE track_id = ? AND app = ?";

/// Runs a kept statement that gives no rows, and gives the number of rows that it changed.
Result<s64> run_kept(db::Connection& db, std::unique_ptr<db::Statement>& slot, std::string_view sql,
                     std::initializer_list<Value> values) {
    auto statement = kept(db, slot, sql);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    const ResetOnExit reset(s);
    if (auto bound = s.bind_all(std::span<const Value>(values.begin(), values.size())); !bound) {
        return bound.error();
    }
    if (auto ran = s.step(); !ran) {
        return ran.error();
    }
    return db.changes();
}

/// Gives an optional integer cell of a query: NULL gives no value.
std::optional<s64> optional_cell(const Value& v) {
    if (const auto* i = std::get_if<s64>(&v)) {
        return *i;
    }
    return std::nullopt;
}

/// Gives the error for a program name that is not valid.
Error invalid_app(std::string_view app) {
    return Error{ErrorCode::invalid_argument, "The program name \"" + std::string(app) + "\" is not valid."};
}

}  // namespace

/// Checks the program name, reads the snapshot of the track, updates the play statistics of the
/// program and inserts the play log row, in one transaction.
Result<PlayId> Library::record_play(const PlayRecord& play) {
    if (!is_valid_app(play.app)) {
        return invalid_app(play.app);
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    std::string title = play.title;
    std::string artist = play.artist;
    std::string album = play.album;
    if (play.track) {
        const TrackId track = *play.track;
        auto statement = kept(*db_, statements_->play_snapshot, play_snapshot_sql);
        if (!statement) {
            return statement.error();
        }
        db::Statement& s = *statement.value();
        const ResetOnExit reset(s);
        if (auto bound = s.bind(1, track); !bound) {
            return bound.error();
        }
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        if (!row.value()) {
            return Error{ErrorCode::not_found, "The track is not in the library."};
        }
        if (title.empty()) {
            title = s.column_text(0);
            artist = s.column_text(1);
            album = s.column_text(2);
        }
        auto bumped = run_kept(*db_, statements_->bump_stats, bump_stats_sql,
                               {play.played_at_ms, play.played_at_ms, track, play.app});
        if (!bumped) {
            return bumped.error();
        }
        if (bumped.value() == 0) {
            auto inserted =
                run_kept(*db_, statements_->insert_stats, insert_stats_sql, {track, play.app, play.played_at_ms});
            if (!inserted) {
                return inserted.error();
            }
        }
    }
    const Value track_value = play.track ? Value{*play.track} : Value{nullptr};
    auto inserted = run_kept(*db_, statements_->insert_play, insert_play_sql,
                             {play.app, track_value, play.played_at_ms, play.source, title, artist, album});
    if (!inserted) {
        return inserted.error();
    }
    const PlayId id = db_->last_insert_id();
    if (auto logged = changed("play_log", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Selects the newest plays of one program, with the optional time and track filters.
Result<std::vector<HistoryEntry>> Library::history(const HistoryQuery& query) {
    if (!is_valid_app(query.app)) {
        return invalid_app(query.app);
    }
    std::string sql = "SELECT id, track_id, played_at_ms, source, title, artist, album FROM play_log WHERE app = ?";
    std::vector<Value> values{query.app};
    if (query.since_ms) {
        sql += " AND played_at_ms >= ?";
        values.emplace_back(*query.since_ms);
    }
    if (query.track) {
        sql += " AND track_id = ?";
        values.emplace_back(*query.track);
    }
    sql += " ORDER BY played_at_ms DESC, id DESC";
    sql += limit_clause(db_->backend());
    values.emplace_back(s64{query.limit});

    auto statement = db_->prepare(sql);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    if (auto bound = s.bind_all(values); !bound) {
        return bound.error();
    }
    std::vector<HistoryEntry> out;
    for (;;) {
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        if (!row.value()) {
            return out;
        }
        HistoryEntry e;
        e.id = s.column_int(0);
        e.app = query.app;
        if (!s.is_null(1)) {
            e.track = s.column_int(1);
        }
        e.played_at_ms = s.column_int(2);
        e.source = s.column_text(3);
        e.title = s.column_text(4);
        e.artist = s.column_text(5);
        e.album = s.column_text(6);
        out.push_back(std::move(e));
    }
}

/// Reads the row of play_stats. No row gives empty statistics.
Result<PlayStats> Library::play_stats(std::string_view app, TrackId id) {
    if (!is_valid_app(app)) {
        return invalid_app(app);
    }
    auto statement = kept(*db_, statements_->read_stats, read_stats_sql);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    const ResetOnExit reset(s);
    const Value values[] = {id, std::string(app)};
    if (auto bound = s.bind_all(values); !bound) {
        return bound.error();
    }
    auto row = s.step();
    if (!row) {
        return row.error();
    }
    PlayStats stats;
    if (row.value()) {
        stats.play_count = s.column_int(0);
        if (!s.is_null(1)) {
            stats.last_played_ms = s.column_int(1);
        }
    }
    return stats;
}

/// Checks the track, then replaces the row of play_stats, in one transaction.
Result<void> Library::set_play_stats(std::string_view app, TrackId id, const PlayStats& stats) {
    if (!is_valid_app(app)) {
        return invalid_app(app);
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto exists = db_->query("SELECT id FROM track WHERE id = ?", {id});
    if (!exists) {
        return exists.error();
    }
    if (exists.value().rows.empty()) {
        return Error{ErrorCode::not_found, "The track is not in the library."};
    }
    const std::string name(app);
    if (auto removed = db_->run("DELETE FROM play_stats WHERE track_id = ? AND app = ?", {id, name}); !removed) {
        return removed.error();
    }
    if (stats.play_count > 0 || stats.last_played_ms) {
        if (auto inserted =
                db_->run("INSERT INTO play_stats (track_id, app, play_count, last_played_ms) VALUES (?, ?, ?, ?)",
                         {id, name, stats.play_count, optional_value(stats.last_played_ms)});
            !inserted) {
            return inserted.error();
        }
    }
    if (auto logged = changed("play_stats", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Selects the rows of play_stats of one program with the highest counts.
Result<std::vector<std::pair<TrackId, PlayStats>>> Library::most_played(std::string_view app, int limit) {
    if (!is_valid_app(app)) {
        return invalid_app(app);
    }
    const std::string sql =
        "SELECT track_id, play_count, last_played_ms FROM play_stats WHERE app = ? AND play_count > 0 "
        "ORDER BY play_count DESC, last_played_ms DESC, track_id DESC" +
        std::string(limit_clause(db_->backend()));
    auto rows = db_->query(sql, {std::string(app), s64{limit}});
    if (!rows) {
        return rows.error();
    }
    std::vector<std::pair<TrackId, PlayStats>> out;
    out.reserve(rows.value().rows.size());
    for (const auto& row : rows.value().rows) {
        out.emplace_back(optional_cell(row[0]).value_or(0),
                         PlayStats{optional_cell(row[1]).value_or(0), optional_cell(row[2])});
    }
    return out;
}

/// Checks the parent folder and inserts the playlist after the last one in the folder.
Result<PlaylistId> Library::create_playlist(std::string_view name, std::optional<PlaylistId> parent, bool is_folder) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (parent) {
        auto kind = db_->query("SELECT is_folder FROM playlist WHERE id = ?", {*parent});
        if (!kind) {
            return kind.error();
        }
        if (kind.value().rows.empty() || std::get<s64>(kind.value().rows[0][0]) == 0) {
            return Error{ErrorCode::invalid_argument, "The parent is not a playlist folder."};
        }
    }
    // The position is read first: MySQL cannot read the table of an INSERT in a subquery.
    auto last = parent ? db_->query("SELECT MAX(sort_order) FROM playlist WHERE parent_id = ?", {*parent})
                       : db_->query("SELECT MAX(sort_order) FROM playlist WHERE parent_id IS NULL");
    if (!last) {
        return last.error();
    }
    const auto* max = std::get_if<s64>(&last.value().rows.at(0).at(0));
    const s64 position = max != nullptr ? *max + 1 : 0;
    auto inserted =
        db_->run("INSERT INTO playlist (name, parent_id, is_folder, sort_order) VALUES (?, ?, ?, ?)",
                 {std::string(name), parent ? Value{*parent} : Value{nullptr}, s64{is_folder ? 1 : 0}, position});
    if (!inserted) {
        return inserted.error();
    }
    const PlaylistId id = db_->last_insert_id();
    if (auto logged = changed("playlist", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates the name.
Result<void> Library::rename_playlist(PlaylistId id, std::string_view name) {
    return logged_one("UPDATE playlist SET name = ? WHERE id = ?", {std::string(name), id},
                      "The playlist does not exist.", "playlist", id, db::ChangeType::update);
}

/// Deletes the playlists in a folder, then the playlist. The foreign keys remove the entries.
Result<void> Library::remove_playlist(PlaylistId id) {
    return logged_tree("playlist", id, "The playlist does not exist.");
}

/// Selects all playlists.
Result<std::vector<Playlist>> Library::playlists() {
    auto rows = db_->query(
        "SELECT id, name, parent_id, is_folder, sort_order FROM playlist ORDER BY COALESCE(parent_id, 0), sort_order, "
        "id");
    if (!rows) {
        return rows.error();
    }
    std::vector<Playlist> out;
    for (const auto& row : rows.value().rows) {
        Playlist p;
        p.id = std::get<s64>(row[0]);
        p.name = std::get<std::string>(row[1]);
        if (const auto* parent = std::get_if<s64>(&row[2])) {
            p.parent = *parent;
        }
        p.is_folder = std::get<s64>(row[3]) != 0;
        p.position = static_cast<int>(std::get<s64>(row[4]));
        out.push_back(std::move(p));
    }
    return out;
}

/// Selects the track IDs of the entries in order.
Result<std::vector<TrackId>> Library::playlist_tracks(PlaylistId id) {
    if (auto entries = playlist_entries(*db_, id); !entries) {
        return entries.error();
    }
    return query_ids(*db_, "SELECT track_id FROM playlist_entry WHERE playlist_id = ? ORDER BY sort_order, id", {id});
}

/// Inserts the new entries, then writes new positions for all the entries.
Result<void> Library::insert_into_playlist(PlaylistId id, std::span<const TrackId> tracks, std::optional<int> index) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto entries = playlist_entries(*db_, id);
    if (!entries) {
        return entries.error();
    }
    const auto count = static_cast<int>(entries.value().size());
    const int at = index.value_or(count);
    if (at < 0 || at > count) {
        return Error{ErrorCode::invalid_argument, "The playlist index is out of range."};
    }
    auto insert = db_->prepare("INSERT INTO playlist_entry (playlist_id, track_id, sort_order) VALUES (?, ?, 0)");
    if (!insert) {
        return insert.error();
    }
    std::vector<s64> added;
    for (const TrackId track : tracks) {
        const Value values[] = {id, track};
        if (auto bound = insert.value()->bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = insert.value()->step(); !ran) {
            return ran.error();
        }
        if (auto reset = insert.value()->reset(); !reset) {
            return reset;
        }
        added.push_back(db_->last_insert_id());
    }
    auto& list = entries.value();
    list.insert(list.begin() + at, added.begin(), added.end());
    if (auto written = write_entry_positions(*db_, list); !written) {
        return written;
    }
    if (auto logged = changed("playlist", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Deletes the entry at the index and writes new positions.
Result<void> Library::remove_from_playlist(PlaylistId id, int index) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto entries = playlist_entries(*db_, id);
    if (!entries) {
        return entries.error();
    }
    auto& list = entries.value();
    if (index < 0 || index >= static_cast<int>(list.size())) {
        return Error{ErrorCode::invalid_argument, "The playlist index is out of range."};
    }
    if (auto removed = db_->run("DELETE FROM playlist_entry WHERE id = ?", {list[static_cast<usize>(index)]});
        !removed) {
        return removed.error();
    }
    list.erase(list.begin() + index);
    if (auto written = write_entry_positions(*db_, list); !written) {
        return written;
    }
    if (auto logged = changed("playlist", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Moves the entry in the ordered list and writes new positions.
Result<void> Library::move_in_playlist(PlaylistId id, int from, int to) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto entries = playlist_entries(*db_, id);
    if (!entries) {
        return entries.error();
    }
    auto& list = entries.value();
    const auto count = static_cast<int>(list.size());
    if (from < 0 || from >= count || to < 0 || to >= count) {
        return Error{ErrorCode::invalid_argument, "The playlist index is out of range."};
    }
    const s64 entry = list[static_cast<usize>(from)];
    list.erase(list.begin() + from);
    list.insert(list.begin() + to, entry);
    if (auto written = write_entry_positions(*db_, list); !written) {
        return written;
    }
    if (auto logged = changed("playlist", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Inserts the crate.
Result<CrateId> Library::create_crate(std::string_view name, std::optional<CrateId> parent) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto inserted = db_->run("INSERT INTO crate (name, parent_id) VALUES (?, ?)",
                             {std::string(name), parent ? Value{*parent} : Value{nullptr}});
    if (!inserted) {
        return inserted.error();
    }
    const CrateId id = db_->last_insert_id();
    if (auto logged = changed("crate", id, db::ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return id;
}

/// Updates the name.
Result<void> Library::rename_crate(CrateId id, std::string_view name) {
    return logged_one("UPDATE crate SET name = ? WHERE id = ?", {std::string(name), id}, "The crate does not exist.",
                      "crate", id, db::ChangeType::update);
}

/// Deletes the child crates, then the crate. The foreign keys remove the entries.
Result<void> Library::remove_crate(CrateId id) {
    return logged_tree("crate", id, "The crate does not exist.");
}

/// Selects all crates.
Result<std::vector<Crate>> Library::crates() {
    auto rows = db_->query("SELECT id, name, parent_id FROM crate ORDER BY name, id");
    if (!rows) {
        return rows.error();
    }
    std::vector<Crate> out;
    for (const auto& row : rows.value().rows) {
        Crate c;
        c.id = std::get<s64>(row[0]);
        c.name = std::get<std::string>(row[1]);
        if (const auto* parent = std::get_if<s64>(&row[2])) {
            c.parent = *parent;
        }
        out.push_back(std::move(c));
    }
    return out;
}

/// Selects the track IDs of the crate.
Result<std::vector<TrackId>> Library::crate_tracks(CrateId id) {
    auto exists = db_->query("SELECT 1 FROM crate WHERE id = ?", {id});
    if (!exists) {
        return exists.error();
    }
    if (exists.value().rows.empty()) {
        return Error{ErrorCode::not_found, "The crate does not exist."};
    }
    return query_ids(*db_, "SELECT track_id FROM crate_track WHERE crate_id = ? ORDER BY track_id", {id});
}

/// Inserts each pair that does not exist yet. The check comes first, because a failed INSERT
/// stops the transaction on PostgreSQL.
Result<void> Library::add_to_crate(CrateId id, std::span<const TrackId> tracks) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto exists = db_->prepare("SELECT COUNT(*) FROM crate_track WHERE crate_id = ? AND track_id = ?");
    if (!exists) {
        return exists.error();
    }
    auto insert = db_->prepare("INSERT INTO crate_track (crate_id, track_id) VALUES (?, ?)");
    if (!insert) {
        return insert.error();
    }
    for (const TrackId track : tracks) {
        const Value values[] = {id, track};
        if (auto bound = exists.value()->bind_all(values); !bound) {
            return bound;
        }
        auto counted = exists.value()->step();
        if (!counted) {
            return counted.error();
        }
        const bool present = counted.value() && exists.value()->column_int(0) > 0;
        if (auto reset = exists.value()->reset(); !reset) {
            return reset;
        }
        if (present) {
            continue;
        }
        if (auto bound = insert.value()->bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = insert.value()->step(); !ran) {
            return ran.error();
        }
        if (auto reset = insert.value()->reset(); !reset) {
            return reset;
        }
    }
    if (auto logged = changed("crate", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Deletes each pair.
Result<void> Library::remove_from_crate(CrateId id, std::span<const TrackId> tracks) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto remove = db_->prepare("DELETE FROM crate_track WHERE crate_id = ? AND track_id = ?");
    if (!remove) {
        return remove.error();
    }
    for (const TrackId track : tracks) {
        const Value values[] = {id, track};
        if (auto bound = remove.value()->bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = remove.value()->step(); !ran) {
            return ran.error();
        }
        if (auto reset = remove.value()->reset(); !reset) {
            return reset;
        }
    }
    if (auto logged = changed("crate", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Runs the FTS5 query, ordered by rank, on SQLite. The servers look for each word with LIKE.
Result<std::vector<TrackId>> Library::search(std::string_view text, const SearchOptions& options) {
    const db::Backend backend = db_->backend();
    if (backend != db::Backend::sqlite) {
        const auto words = words_of(text);
        if (words.empty()) {
            return std::vector<TrackId>{};
        }
        auto statement = db_->prepare(server_search_sql(backend, words.size()));
        if (!statement) {
            return statement.error();
        }
        db::Statement& s = *statement.value();
        int index = 1;
        for (const std::string_view word : words) {
            const Value pattern = backend == db::Backend::firebird ? std::string(word) : like_pattern(word);
            for (usize c = 0; c < std::size(search_columns); ++c) {
                if (auto bound = s.bind(index++, pattern); !bound) {
                    return bound.error();
                }
            }
        }
        if (auto bound = s.bind(index, s64{options.limit}); !bound) {
            return bound.error();
        }
        std::vector<TrackId> ids;
        for (;;) {
            auto row = s.step();
            if (!row) {
                return row.error();
            }
            if (!row.value()) {
                return ids;
            }
            ids.push_back(s.column_int(0));
        }
    }
    const std::string query = fts_query(text);
    if (query.empty()) {
        return std::vector<TrackId>{};
    }
    return query_ids(*db_, "SELECT rowid FROM track_fts WHERE track_fts MATCH ? ORDER BY rank LIMIT ?",
                     {query, s64{options.limit}});
}

/// Selects the cue rows of the track in the order of their positions.
Result<std::vector<Cue>> Library::cues(TrackId id) {
    if (auto exists = require_track(*db_, id); !exists) {
        return exists.error();
    }
    auto rows = db_->query(
        "SELECT kind, slot, start_ms, end_ms, name, color FROM cue_point WHERE track_id = ? ORDER BY start_ms, id",
        {id});
    if (!rows) {
        return rows.error();
    }
    std::vector<Cue> out;
    out.reserve(rows.value().rows.size());
    for (auto& row : rows.value().rows) {
        Cue c;
        c.kind = static_cast<CueKind>(std::get<s64>(row[0]));
        c.slot = static_cast<int>(std::get<s64>(row[1]));
        c.start_ms = as_double(row[2]);
        if (!std::holds_alternative<std::nullptr_t>(row[3])) {
            c.end_ms = as_double(row[3]);
        }
        if (auto* name = std::get_if<std::string>(&row[4])) {
            c.name = std::move(*name);
        }
        if (const auto* color = std::get_if<s64>(&row[5])) {
            c.color = static_cast<u32>(*color);
        }
        out.push_back(std::move(c));
    }
    return out;
}

/// Deletes the cue rows of the track and inserts the new ones, in one transaction.
Result<void> Library::set_cues(TrackId id, std::span<const Cue> cues) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto exists = require_track(*db_, id); !exists) {
        return exists;
    }
    if (auto removed = db_->run("DELETE FROM cue_point WHERE track_id = ?", {id}); !removed) {
        return removed.error();
    }
    auto insert = db_->prepare(
        "INSERT INTO cue_point (track_id, kind, slot, start_ms, end_ms, name, color) VALUES (?, ?, ?, ?, ?, ?, ?)");
    if (!insert) {
        return insert.error();
    }
    for (const Cue& c : cues) {
        const Value values[] = {id,
                                s64{static_cast<u8>(c.kind)},
                                s64{c.slot},
                                c.start_ms,
                                c.end_ms ? Value{*c.end_ms} : Value{nullptr},
                                c.name,
                                c.color ? Value{s64{*c.color}} : Value{nullptr}};
        if (auto bound = insert.value()->bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = insert.value()->step(); !ran) {
            return ran.error();
        }
        if (auto reset = insert.value()->reset(); !reset) {
            return reset;
        }
    }
    if (auto logged = changed("track", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Selects the beat markers of the track in the order of their positions.
Result<std::vector<BeatMarker>> Library::beat_grid(TrackId id) {
    if (auto exists = require_track(*db_, id); !exists) {
        return exists.error();
    }
    auto rows = db_->query(
        "SELECT position_ms, bpm, beat_in_bar FROM beat_marker WHERE track_id = ? ORDER BY position_ms, id", {id});
    if (!rows) {
        return rows.error();
    }
    std::vector<BeatMarker> out;
    out.reserve(rows.value().rows.size());
    for (const auto& row : rows.value().rows) {
        out.push_back({as_double(row[0]), as_double(row[1]), static_cast<int>(std::get<s64>(row[2]))});
    }
    return out;
}

/// Deletes the beat markers of the track and inserts the new ones, in one transaction.
Result<void> Library::set_beat_grid(TrackId id, std::span<const BeatMarker> markers) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto exists = require_track(*db_, id); !exists) {
        return exists;
    }
    if (auto removed = db_->run("DELETE FROM beat_marker WHERE track_id = ?", {id}); !removed) {
        return removed.error();
    }
    auto insert = db_->prepare("INSERT INTO beat_marker (track_id, position_ms, bpm, beat_in_bar) VALUES (?, ?, ?, ?)");
    if (!insert) {
        return insert.error();
    }
    for (const BeatMarker& m : markers) {
        const Value values[] = {id, m.position_ms, m.bpm, s64{m.beat_in_bar}};
        if (auto bound = insert.value()->bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = insert.value()->step(); !ran) {
            return ran.error();
        }
        if (auto reset = insert.value()->reset(); !reset) {
            return reset;
        }
    }
    if (auto logged = changed("track", id, db::ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

// Fingerprints

namespace {

/// Gives the items of a fingerprint as little-endian bytes.
db::Blob items_to_blob(std::span<const u32> items) {
    db::Blob blob(items.size() * 4);
    for (usize i = 0; i < items.size(); ++i) {
        for (usize b = 0; b < 4; ++b) {
            blob[i * 4 + b] = static_cast<std::byte>((items[i] >> (8 * b)) & 0xFFU);
        }
    }
    return blob;
}

/// Gives the items of a fingerprint from little-endian bytes.
std::vector<u32> items_from_blob(const db::Blob& blob) {
    std::vector<u32> items(blob.size() / 4);
    for (usize i = 0; i < items.size(); ++i) {
        u32 v = 0;
        for (usize b = 0; b < 4; ++b) {
            v |= static_cast<u32>(std::to_integer<u8>(blob[i * 4 + b])) << (8 * b);
        }
        items[i] = v;
    }
    return items;
}

}  // namespace

/// Replaces the fingerprint and the keys of a track in one transaction.
Result<void> Library::set_fingerprint(TrackId id, const TrackFingerprint& fingerprint) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto exists = require_track(*db_, id); !exists) {
        return exists;
    }
    for (const char* sql :
         {"DELETE FROM track_fingerprint WHERE track_id = ?", "DELETE FROM track_fingerprint_key WHERE track_id = ?"}) {
        if (auto removed = db_->run(sql, {id}); !removed) {
            return removed.error();
        }
    }
    if (auto added = db_->run(
            "INSERT INTO track_fingerprint (track_id, algorithm, item_ms, duration_ms, items) VALUES (?, ?, ?, ?, ?)",
            {id, s64{fingerprint.algorithm}, s64{fingerprint.item_ms}, fingerprint.duration_ms,
             items_to_blob(fingerprint.items)});
        !added) {
        return added.error();
    }
    auto insert = db_->prepare("INSERT INTO track_fingerprint_key (fp_key, track_id) VALUES (?, ?)");
    if (!insert) {
        return insert.error();
    }
    for (const u32 key : fingerprint_keys(fingerprint.items)) {
        const Value values[] = {s64{key}, id};
        if (auto bound = insert.value()->bind_all(values); !bound) {
            return bound;
        }
        if (auto ran = insert.value()->step(); !ran) {
            return ran.error();
        }
        if (auto reset = insert.value()->reset(); !reset) {
            return reset;
        }
    }
    return batch.value().commit();
}

/// Reads the fingerprint row of a track.
Result<std::optional<TrackFingerprint>> Library::fingerprint(TrackId id) {
    auto rows =
        db_->query("SELECT algorithm, item_ms, duration_ms, items FROM track_fingerprint WHERE track_id = ?", {id});
    if (!rows) {
        return rows.error();
    }
    if (rows.value().rows.empty()) {
        return std::optional<TrackFingerprint>{};
    }
    const auto& row = rows.value().rows.front();
    TrackFingerprint fp;
    fp.algorithm = static_cast<s32>(std::get<s64>(row[0]));
    fp.item_ms = static_cast<u32>(std::get<s64>(row[1]));
    fp.duration_ms = std::get<s64>(row[2]);
    if (const auto* blob = std::get_if<db::Blob>(&row[3])) {
        fp.items = items_from_blob(*blob);
    }
    return std::optional<TrackFingerprint>(std::move(fp));
}

/// Removes the fingerprint and the keys of a track.
Result<void> Library::remove_fingerprint(TrackId id) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    for (const char* sql :
         {"DELETE FROM track_fingerprint WHERE track_id = ?", "DELETE FROM track_fingerprint_key WHERE track_id = ?"}) {
        if (auto removed = db_->run(sql, {id}); !removed) {
            return removed.error();
        }
    }
    return batch.value().commit();
}

/// Selects the tracks with no fingerprint row, in the order of their IDs.
Result<std::vector<TrackId>> Library::tracks_without_fingerprint(int limit) {
    auto ids = query_ids(*db_,
                         "SELECT t.id FROM track t LEFT JOIN track_fingerprint f ON f.track_id = t.id "
                         "WHERE f.track_id IS NULL ORDER BY t.id",
                         {});
    if (!ids) {
        return ids.error();
    }
    auto out = std::move(ids).value();
    if (limit >= 0 && out.size() > static_cast<usize>(limit)) {
        out.resize(static_cast<usize>(limit));
    }
    return out;
}

/// Counts the shared keys of each track, in groups of keys that every back end accepts in one IN list.
Result<std::vector<FingerprintCandidate>> Library::fingerprint_candidates(std::span<const u32> keys, int limit) {
    std::vector<u32> unique(keys.begin(), keys.end());
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    std::map<TrackId, s64> hits;
    constexpr usize group = 200;
    for (usize start = 0; start < unique.size(); start += group) {
        const usize count = std::min(group, unique.size() - start);
        std::string sql = "SELECT track_id FROM track_fingerprint_key WHERE fp_key IN (";
        for (usize i = 0; i < count; ++i) {
            sql += i == 0 ? "?" : ", ?";
        }
        sql += ")";
        auto statement = db_->prepare(sql);
        if (!statement) {
            return statement.error();
        }
        db::Statement& s = *statement.value();
        for (usize i = 0; i < count; ++i) {
            if (auto bound = s.bind(static_cast<int>(i + 1), Value{s64{unique[start + i]}}); !bound) {
                return bound.error();
            }
        }
        for (;;) {
            auto row = s.step();
            if (!row) {
                return row.error();
            }
            if (!row.value()) {
                break;
            }
            ++hits[s.column_int(0)];
        }
    }
    std::vector<FingerprintCandidate> out;
    out.reserve(hits.size());
    for (const auto& [track, n] : hits) {
        out.push_back({track, n});
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const FingerprintCandidate& a, const FingerprintCandidate& b) { return a.hits > b.hits; });
    if (limit >= 0 && out.size() > static_cast<usize>(limit)) {
        out.resize(static_cast<usize>(limit));
    }
    return out;
}

}  // namespace dc::library
