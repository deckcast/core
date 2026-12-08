# dc_library

`dc_library` is layer 3 of core. It keeps the music library in a `dc_db` database: tracks, playlists, crates, play history and full-text search. It uses `dc_db`, and `dc_tags` to read files.

A `Library` is for one thread at a time, as its connection is. It is not for the audio thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/library/library.hpp` | `Library`, `Track`, `Playlist`, `Crate`, `HistoryEntry`, `ScanResult` and `SearchOptions` |

## Open

`Library::open(config)` opens or makes the database and runs the schema migrations. This version has the SQLite schema only. A server back end gives `unsupported` until its schema comes (see the roadmap). A database that a newer program made gives `unsupported`.

`connection()` gives the database connection. Use it for a transaction around many changes (see "Transactions").

## Tracks

`Track` holds the file (path, size and time), the tags, the audio properties and the library data: rating (0 to 5), colour, play count, last play and date added.

| Function | Effect |
| --- | --- |
| `add_track()` | Adds a track. A path that is already in the library gives `conflict`. When `date_added_ms` is 0, it becomes now. |
| `update_track()` | Writes all the fields of a track. A missing ID gives `not_found`. |
| `remove_track()` | Removes a track, and its playlist entries, crate entries and history. |
| `find_track()`, `find_track_by_path()` | Give the track, or no value. |
| `track_count()` | Gives the number of tracks. |
| `scan_file()` | Adds a file, or reads its tags again when its size or time changed. The rating, colour, plays and date added stay. |

The library stores each path in a normal form: `lexically_normal()`, with "/" separators, in UTF-8. Thus `/music/./a.mp3` and `/music/a.mp3` are the same track. The library does not change the case of a path.

`file_mtime` is only for change detection. Its clock is the file-system clock, not the calendar.

## Play history

`record_play(id, played_at_ms, source)` adds a history entry, adds 1 to the play count and sets the last play. An older play does not move the last play back. `source` tells which program or deck played the track, for example `floor:deck1`.

`history(limit)` gives the plays from the newest to the oldest.

## Playlists

A playlist has an order, and a track can occur in it more than one time. A folder holds playlists and no tracks. Folders can hold folders.

| Function | Effect |
| --- | --- |
| `create_playlist(name, parent, is_folder)` | Makes a playlist or a folder at the end of its folder. The parent must be a folder. |
| `rename_playlist()`, `remove_playlist()` | Change the name, or remove the playlist or the folder and all that it holds. |
| `playlists()` | Gives all playlists and folders, ordered by folder and position. |
| `playlist_tracks()` | Gives the tracks in order. |
| `insert_into_playlist(id, tracks, index)` | Inserts tracks before the entry at the index, or at the end. |
| `remove_from_playlist(id, index)` | Removes one entry. |
| `move_in_playlist(id, from, to)` | Moves one entry. |

An index out of range gives `invalid_argument`. A track that is not in the library gives `conflict`.

## Crates

A crate is a set of tracks with no order. A track occurs in a crate one time only. Crates can hold crates. `remove_crate()` removes the crate and its child crates. The tracks stay in the library.

## Search

`search(text)` finds the tracks that contain all the words of the text, best matches first. Each word matches the start of a word in the title, artist, album, album artist, genre, composer, label, comment, grouping or key. Case and accents are ignored: "beyonce" finds "Beyoncé". Characters with a meaning in the search syntax (quotes, brackets, `*`, `-`, `AND`, `OR`, `NOT`) are only text. `SearchOptions::limit` sets the maximum number of results (default 200).

SQLite uses an FTS5 index, which triggers keep up to date. A change to a field that is not in the index, for example the play count, does not touch the index.

## Transactions

Each function that makes more than one change uses a transaction. When the caller has a transaction open on `connection()`, the library uses it and does not commit. Thus an import can add many tracks in one transaction, which is much faster:

```cpp
auto t = dc::db::Transaction::begin(library->connection());
for (const auto& file : files) {
    library->scan_file(file);
}
t.value().commit();
```

## Schema

The SQLite schema is in `libs/library/src/schema_sqlite.cpp`, as `dc_db` migrations. The column names avoid words that MySQL or SQL Server reserve (`musical_key`, `track_grouping`, `release_date`), so that the server schemas can use the same names.

| Table | Contents |
| --- | --- |
| `track` | One row for each file |
| `track_fts` | The FTS5 search index of `track` |
| `playlist`, `playlist_entry` | Playlists, folders and their ordered entries |
| `crate`, `crate_track` | Crates and their tracks |
| `play_history` | One row for each play |

## Benchmarks

`dc_library_bench` measures `add_track()` in one transaction, a two-word search in 20,000 tracks and `find_track()`. The library keeps the prepared statements of the frequent operations, so that it does not prepare them again for each call.

## Not in this version

Smart crates (rule queries), import and export of other formats, and the analysis cache come in later PRs.
