// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/sam_broadcaster.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <map>
#include <set>

#include "common.hpp"

namespace dc::exchange {

namespace {

/// Gives a value as text. Numbers are converted. NULL gives an empty text.
std::string text_of(const db::Value& v) {
    if (const auto* s = std::get_if<std::string>(&v)) {
        return std::string(detail::trim(*s));
    }
    if (const auto* i = std::get_if<std::int64_t>(&v)) {
        return std::to_string(*i);
    }
    if (const auto* d = std::get_if<double>(&v)) {
        return std::to_string(std::llround(*d));
    }
    return {};
}

/// Gives a value as an integer. Text is converted. Other values give 0.
std::int64_t int_of(const db::Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v)) {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&v)) {
        return std::llround(*d);
    }
    if (const auto* s = std::get_if<std::string>(&v)) {
        return std::llround(detail::parse_double(*s).value_or(0.0));
    }
    return 0;
}

/// Reads "YYYY-MM-DD HH:MM:SS" (more digits after it are ignored) as a local time, and gives ms
/// since 1970 (UTC). Gives no value for other text.
std::optional<std::int64_t> local_time_ms(std::string_view text) {
    text = detail::trim(text);
    if (text.size() < 19 || text[4] != '-' || text[7] != '-' || (text[10] != ' ' && text[10] != 'T') ||
        text[13] != ':' || text[16] != ':') {
        return std::nullopt;
    }
    const auto part = [&](std::size_t at, std::size_t n) -> std::optional<int> {
        int v = 0;
        const auto [end, ec] = std::from_chars(text.data() + at, text.data() + at + n, v);
        if (ec != std::errc{} || end != text.data() + at + n) {
            return std::nullopt;
        }
        return v;
    };
    const auto y = part(0, 4);
    const auto mo = part(5, 2);
    const auto d = part(8, 2);
    const auto h = part(11, 2);
    const auto mi = part(14, 2);
    const auto s = part(17, 2);
    if (!y || !mo || !d || !h || !mi || !s || *mo < 1 || *mo > 12 || *d < 1 || *d > 31) {
        return std::nullopt;
    }
    std::tm tm{};
    tm.tm_year = *y - 1900;
    tm.tm_mon = *mo - 1;
    tm.tm_mday = *d;
    tm.tm_hour = *h;
    tm.tm_min = *mi;
    tm.tm_sec = *s;
    tm.tm_isdst = -1;  // The C library finds daylight saving time.
    const std::time_t t = std::mktime(&tm);
    if (t == static_cast<std::time_t>(-1)) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(t) * 1000;
}

/// The columns of songlist that the import reads, in the order of the row.
constexpr std::string_view song_columns =
    "SELECT ID, filename, duration, artist, title, album, albumyear, genre, label, composer, ISRC, UPC, catalog, "
    "trackno, info, bpm, rating, count_played FROM songlist ORDER BY ID";

/// Makes a track from a row of song_columns.
library::Track track_from(const std::vector<db::Value>& r, const ImportOptions& options) {
    library::Track t;
    t.path = map_path(path_from_utf8(detail::windows_separators(text_of(r[1]))), options.path_prefixes);
    t.length_ms = std::max<std::int64_t>(0, int_of(r[2]));
    t.artist = text_of(r[3]);
    t.title = text_of(r[4]);
    t.album = text_of(r[5]);
    const std::string year = text_of(r[6]);
    if (year.size() == 4 && year != "0000") {
        t.date = year;
    }
    t.genre = text_of(r[7]);
    t.label = text_of(r[8]);
    t.composer = text_of(r[9]);
    t.isrc = text_of(r[10]);
    t.barcode = text_of(r[11]);
    t.catalog_number = text_of(r[12]);
    if (const auto n = int_of(r[13]); n > 0 && n < 10000) {
        t.track_number = static_cast<int>(n);
    }
    t.comment = text_of(r[14]);
    if (const auto bpm = int_of(r[15]); bpm > 0) {
        t.bpm = static_cast<double>(bpm);
    }
    t.rating = static_cast<int>(std::clamp<std::int64_t>(int_of(r[16]), 0, 5));
    t.play_count = std::max<std::int64_t>(0, int_of(r[17]));
    return t;
}

/// Makes the crates of the category tree. A category whose parent is missing goes to the top.
/// Gives the crate of each category ID.
Result<std::map<std::int64_t, library::CrateId>> import_categories(library::Library& library, db::Connection& sam,
                                                                   Report& report) {
    auto rows = sam.query("SELECT ID, name, parentID FROM category ORDER BY ID");
    if (!rows) {
        return rows.error();
    }
    struct Category {
        std::string name;
        std::int64_t parent{0};
    };
    std::map<std::int64_t, Category> all;
    for (const auto& r : rows.value().rows) {
        all[int_of(r[0])] = {text_of(r[1]), int_of(r[2])};
    }
    auto existing = library.crates();
    if (!existing) {
        return existing.error();
    }
    std::vector<library::Crate> known = std::move(existing).value();
    std::map<std::int64_t, library::CrateId> made;
    // Makes a category after its parent. The depth limit stops a loop of parents.
    const auto make = [&](auto& self, std::int64_t id, int depth) -> Result<library::CrateId> {
        if (const auto found = made.find(id); found != made.end()) {
            return found->second;
        }
        const Category& c = all.at(id);
        std::optional<library::CrateId> parent;
        if (c.parent != 0 && c.parent != id && all.contains(c.parent) && depth < 32) {
            auto p = self(self, c.parent, depth + 1);
            if (!p) {
                return p.error();
            }
            parent = p.value();
        }
        for (const library::Crate& k : known) {
            if (k.name == c.name && k.parent == parent) {
                made[id] = k.id;
                return k.id;
            }
        }
        auto crate = library.create_crate(c.name, parent);
        if (!crate) {
            return crate.error();
        }
        known.push_back({crate.value(), c.name, parent});
        made[id] = crate.value();
        ++report.crates;
        return crate.value();
    };
    for (const auto& [id, c] : all) {
        if (auto crate = make(make, id, 0); !crate) {
            return crate.error();
        }
    }
    return made;
}

}  // namespace

/// Reads the songs, the categories and the history, in one transaction of the library.
Result<Report> import_sam_broadcaster(library::Library& library, db::Connection& sam, const ImportOptions& options) {
    auto batch = detail::Batch::begin(library.connection());
    if (!batch) {
        return batch.error();
    }
    Report report;

    auto songs = sam.query(song_columns);
    if (!songs) {
        return Error{songs.error().code, "The SAM database has no readable songlist table. " + songs.error().message};
    }
    std::map<std::int64_t, library::TrackId> by_song;
    std::map<std::string, library::TrackId> by_file;
    std::map<library::TrackId, std::int64_t> sam_plays;
    for (const auto& r : songs.value().rows) {
        if (text_of(r[1]).empty()) {
            continue;
        }
        library::Track incoming = track_from(r, options);
        // The history adds the plays. The count of SAM is applied at the end.
        const std::int64_t count = incoming.play_count;
        incoming.play_count = 0;
        auto id = detail::find_or_add(library, incoming, options, report);
        if (!id) {
            return id.error();
        }
        by_song[int_of(r[0])] = id.value();
        by_file[text_of(r[1])] = id.value();
        sam_plays[id.value()] = count;
    }

    auto crates = import_categories(library, sam, report);
    if (!crates) {
        return crates.error();
    }
    auto members = sam.query("SELECT songID, categoryID FROM categorylist ORDER BY categoryID, sortID, ID");
    if (!members) {
        return members.error();
    }
    std::map<library::CrateId, std::vector<library::TrackId>> crate_tracks;
    for (const auto& r : members.value().rows) {
        const auto song = by_song.find(int_of(r[0]));
        const auto crate = crates.value().find(int_of(r[1]));
        if (song != by_song.end() && crate != crates.value().end()) {
            crate_tracks[crate->second].push_back(song->second);
        }
    }
    for (const auto& [crate, tracks] : crate_tracks) {
        if (auto added = library.add_to_crate(crate, tracks); !added) {
            return added.error();
        }
    }

    // Only the plays after the newest play of an earlier import.
    auto newest = library.connection().query("SELECT MAX(played_at_ms) FROM play_history WHERE source = ?",
                                             {std::string(sam_history_source)});
    if (!newest) {
        return newest.error();
    }
    const std::int64_t after = int_of(newest.value().rows.at(0).at(0));
    auto history = sam.query("SELECT songID, filename, date_played FROM historylist ORDER BY date_played, ID");
    if (!history) {
        return history.error();
    }
    std::set<library::TrackId> played;
    for (const auto& r : history.value().rows) {
        const auto when = local_time_ms(text_of(r[2]));
        if (!when || *when <= after) {
            continue;
        }
        auto track = by_song.find(int_of(r[0]));
        std::optional<library::TrackId> id;
        if (track != by_song.end()) {
            id = track->second;
        } else if (const auto file = by_file.find(text_of(r[1])); file != by_file.end()) {
            id = file->second;
        }
        if (!id) {
            continue;  // A song that is no longer in the songlist.
        }
        if (auto recorded = library.record_play(*id, *when, sam_history_source); !recorded) {
            return recorded.error();
        }
        played.insert(*id);
    }
    // record_play() counts each play. SAM also counts plays that its history no longer has: keep
    // the higher count.
    for (const auto& [id, count] : sam_plays) {
        auto t = library.find_track(id);
        if (!t) {
            return t.error();
        }
        if (t.value() && t.value()->play_count < count) {
            library::Track changed = *t.value();
            changed.play_count = count;
            if (auto updated = library.update_track(changed); !updated) {
                return updated.error();
            }
        }
    }
    if (auto committed = batch.value().commit(); !committed) {
        return committed.error();
    }
    return report;
}

}  // namespace dc::exchange
