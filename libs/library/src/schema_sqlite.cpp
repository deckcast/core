// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "schema.hpp"

namespace dc::library::detail {

namespace {

/// Version 1: tracks with full-text search, playlists, crates and play history.
///
/// Column names avoid words that MySQL or SQL Server reserve (KEY, GROUPING), so that the server
/// schemas can use the same names.
constexpr std::string_view v1 = R"sql(
CREATE TABLE track (
    id INTEGER PRIMARY KEY,
    path TEXT NOT NULL UNIQUE,
    file_size INTEGER NOT NULL DEFAULT 0,
    file_mtime INTEGER NOT NULL DEFAULT 0,
    title TEXT NOT NULL DEFAULT '',
    artist TEXT NOT NULL DEFAULT '',
    album TEXT NOT NULL DEFAULT '',
    album_artist TEXT NOT NULL DEFAULT '',
    genre TEXT NOT NULL DEFAULT '',
    composer TEXT NOT NULL DEFAULT '',
    comment TEXT NOT NULL DEFAULT '',
    track_grouping TEXT NOT NULL DEFAULT '',
    label TEXT NOT NULL DEFAULT '',
    isrc TEXT NOT NULL DEFAULT '',
    catalog_number TEXT NOT NULL DEFAULT '',
    barcode TEXT NOT NULL DEFAULT '',
    musical_key TEXT NOT NULL DEFAULT '',
    release_date TEXT NOT NULL DEFAULT '',
    track_number INTEGER,
    track_total INTEGER,
    disc_number INTEGER,
    disc_total INTEGER,
    bpm REAL,
    replay_gain_track REAL,
    replay_gain_album REAL,
    length_ms INTEGER NOT NULL DEFAULT 0,
    bitrate_kbps INTEGER NOT NULL DEFAULT 0,
    sample_rate INTEGER NOT NULL DEFAULT 0,
    channels INTEGER NOT NULL DEFAULT 0,
    bits_per_sample INTEGER NOT NULL DEFAULT 0,
    rating INTEGER NOT NULL DEFAULT 0 CHECK (rating BETWEEN 0 AND 5),
    color INTEGER,
    play_count INTEGER NOT NULL DEFAULT 0,
    last_played_ms INTEGER,
    date_added_ms INTEGER NOT NULL
);
CREATE INDEX track_artist ON track (artist);
CREATE INDEX track_album ON track (album);

CREATE VIRTUAL TABLE track_fts USING fts5 (
    title, artist, album, album_artist, genre, composer, label, comment, track_grouping, musical_key,
    content = 'track', content_rowid = 'id', tokenize = 'unicode61 remove_diacritics 2'
);
CREATE TRIGGER track_fts_insert AFTER INSERT ON track BEGIN
    INSERT INTO track_fts (rowid, title, artist, album, album_artist, genre, composer, label, comment,
                           track_grouping, musical_key)
    VALUES (new.id, new.title, new.artist, new.album, new.album_artist, new.genre, new.composer, new.label,
            new.comment, new.track_grouping, new.musical_key);
END;
CREATE TRIGGER track_fts_delete AFTER DELETE ON track BEGIN
    INSERT INTO track_fts (track_fts, rowid, title, artist, album, album_artist, genre, composer, label, comment,
                           track_grouping, musical_key)
    VALUES ('delete', old.id, old.title, old.artist, old.album, old.album_artist, old.genre, old.composer,
            old.label, old.comment, old.track_grouping, old.musical_key);
END;
CREATE TRIGGER track_fts_update
AFTER UPDATE OF title, artist, album, album_artist, genre, composer, label, comment, track_grouping, musical_key
ON track BEGIN
    INSERT INTO track_fts (track_fts, rowid, title, artist, album, album_artist, genre, composer, label, comment,
                           track_grouping, musical_key)
    VALUES ('delete', old.id, old.title, old.artist, old.album, old.album_artist, old.genre, old.composer,
            old.label, old.comment, old.track_grouping, old.musical_key);
    INSERT INTO track_fts (rowid, title, artist, album, album_artist, genre, composer, label, comment,
                           track_grouping, musical_key)
    VALUES (new.id, new.title, new.artist, new.album, new.album_artist, new.genre, new.composer, new.label,
            new.comment, new.track_grouping, new.musical_key);
END;

CREATE TABLE playlist (
    id INTEGER PRIMARY KEY,
    name TEXT NOT NULL,
    parent_id INTEGER REFERENCES playlist (id) ON DELETE CASCADE,
    is_folder INTEGER NOT NULL DEFAULT 0,
    position INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX playlist_parent ON playlist (parent_id, position);

CREATE TABLE playlist_entry (
    id INTEGER PRIMARY KEY,
    playlist_id INTEGER NOT NULL REFERENCES playlist (id) ON DELETE CASCADE,
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    position INTEGER NOT NULL
);
CREATE INDEX playlist_entry_order ON playlist_entry (playlist_id, position);
CREATE INDEX playlist_entry_track ON playlist_entry (track_id);

CREATE TABLE crate (
    id INTEGER PRIMARY KEY,
    name TEXT NOT NULL,
    parent_id INTEGER REFERENCES crate (id) ON DELETE CASCADE
);

CREATE TABLE crate_track (
    crate_id INTEGER NOT NULL REFERENCES crate (id) ON DELETE CASCADE,
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    PRIMARY KEY (crate_id, track_id)
);
CREATE INDEX crate_track_track ON crate_track (track_id);

CREATE TABLE play_history (
    id INTEGER PRIMARY KEY,
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    played_at_ms INTEGER NOT NULL,
    source TEXT NOT NULL DEFAULT ''
);
CREATE INDEX play_history_time ON play_history (played_at_ms);
CREATE INDEX play_history_track ON play_history (track_id);
)sql";

/// Version 2: "position" becomes "sort_order", because Firebird reserves POSITION and the schemas
/// of all back ends use the same column names. The indexes follow the renamed columns.
constexpr std::string_view v2 = R"sql(
ALTER TABLE playlist RENAME COLUMN position TO sort_order;
ALTER TABLE playlist_entry RENAME COLUMN position TO sort_order;
)sql";

/// Version 3: cue points, loops and beat grids, for DJ programs and their import and export.
constexpr std::string_view v3 = R"sql(
CREATE TABLE cue_point (
    id INTEGER PRIMARY KEY,
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    kind INTEGER NOT NULL,
    slot INTEGER NOT NULL DEFAULT -1,
    start_ms REAL NOT NULL,
    end_ms REAL,
    name TEXT NOT NULL DEFAULT '',
    color INTEGER
);
CREATE INDEX cue_point_track ON cue_point (track_id, start_ms);

CREATE TABLE beat_marker (
    id INTEGER PRIMARY KEY,
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    position_ms REAL NOT NULL,
    bpm REAL NOT NULL,
    beat_in_bar INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX beat_marker_track ON beat_marker (track_id, position_ms);
)sql";

/// Version 4: acoustic fingerprints of the tracks, and the keys that find them (track_match.hpp).
constexpr std::string_view v4 = R"sql(
CREATE TABLE track_fingerprint (
    track_id INTEGER PRIMARY KEY REFERENCES track (id) ON DELETE CASCADE,
    algorithm INTEGER NOT NULL,
    item_ms INTEGER NOT NULL,
    duration_ms INTEGER NOT NULL,
    items BLOB NOT NULL
);

CREATE TABLE track_fingerprint_key (
    fp_key INTEGER NOT NULL,
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    PRIMARY KEY (fp_key, track_id)
) WITHOUT ROWID;
CREATE INDEX track_fingerprint_key_track ON track_fingerprint_key (track_id);
)sql";

/// Version 5: each program has its own play history and play statistics. play_log holds the plays
/// with the program, a snapshot of the tags, and a track that can be NULL (an item that is not in
/// the library, or a track that was removed). play_stats holds the count and the last play of each
/// track in each program. Version 6 fills them from play_history.
constexpr std::string_view v5 = R"sql(
CREATE TABLE play_log (
    id INTEGER PRIMARY KEY,
    app TEXT NOT NULL,
    track_id INTEGER REFERENCES track (id) ON DELETE SET NULL,
    played_at_ms INTEGER NOT NULL,
    source TEXT NOT NULL DEFAULT '',
    title TEXT NOT NULL DEFAULT '',
    artist TEXT NOT NULL DEFAULT '',
    album TEXT NOT NULL DEFAULT ''
);
CREATE INDEX play_log_app_time ON play_log (app, played_at_ms);
CREATE INDEX play_log_track ON play_log (track_id);

CREATE TABLE play_stats (
    track_id INTEGER NOT NULL REFERENCES track (id) ON DELETE CASCADE,
    app TEXT NOT NULL,
    play_count INTEGER NOT NULL DEFAULT 0,
    last_played_ms INTEGER,
    PRIMARY KEY (track_id, app)
) WITHOUT ROWID;
CREATE INDEX play_stats_app_count ON play_stats (app, play_count, last_played_ms);

)sql";

/// Version 6: copies the rows of play_history to play_log, with a program from their source, and
/// makes play_stats from them. play_history and the columns track.play_count and
/// track.last_played_ms are no longer written. This is a step of its own, because Firebird cannot
/// use a table in the transaction that creates it. The copies run only into empty tables.
constexpr std::string_view v6 = R"sql(
INSERT INTO play_log (app, track_id, played_at_ms, source, title, artist, album)
SELECT TRIM(CASE
        WHEN h.source = 'sam' OR h.source LIKE 'air%' THEN 'air'
        WHEN h.source = 'karma' OR h.source LIKE 'vox%' THEN 'vox'
        WHEN h.source LIKE 'floor%' THEN 'floor'
        WHEN h.source LIKE 'roll%' THEN 'roll'
        WHEN h.source LIKE 'dub%' THEN 'dub'
        WHEN h.source LIKE 'label%' THEN 'label'
        WHEN h.source LIKE 'keep%' THEN 'keep'
        ELSE 'legacy'
    END), h.track_id, h.played_at_ms, h.source, t.title, t.artist, t.album
FROM play_history h JOIN track t ON t.id = h.track_id
WHERE NOT EXISTS (SELECT 1 FROM play_log)
ORDER BY h.id;
INSERT INTO play_stats (track_id, app, play_count, last_played_ms)
SELECT track_id, app, COUNT(*), MAX(played_at_ms) FROM play_log
WHERE track_id IS NOT NULL AND NOT EXISTS (SELECT 1 FROM play_stats)
GROUP BY track_id, app;
)sql";

/// The steps, in order.
constexpr db::Migration steps[] = {
    {1, "tracks, full-text search, playlists, crates and play history", v1},
    {2, "playlist positions are sort_order", v2},
    {3, "cue points, loops and beat grids", v3},
    {4, "acoustic fingerprints", v4},
    {5, "play history and statistics for each program", v5},
    {6, "copy the old play history to each program", v6},
};

}  // namespace

/// Gives the table of steps.
std::span<const db::Migration> sqlite_schema() noexcept {
    return steps;
}

}  // namespace dc::library::detail
