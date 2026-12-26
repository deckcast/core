# dc_library

`dc_library` is layer 3 of core. It keeps the music library in a `dc_db` database: tracks, playlists, crates, play history and full-text search. It also keeps the songs that guests request. It uses `dc_db`, and `dc_tags` to read files. The AcoustID copy uses `dc_net` to download, when the build has it.

A `Library` is for one thread at a time, as its connection is. It is not for the audio thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/library/library.hpp` | `Library`, `Track`, `Playlist`, `Crate`, `PlayRecord`, `HistoryEntry`, `HistoryQuery`, `PlayStats`, `ScanResult` and `SearchOptions` |
| `deckcast/library/acoustid_mirror.hpp` | `AcoustIdMirror`, `AcoustIdMirrorSettings`, `plan_mirror_sync`, `sync_mirror`, `MirrorFetcher`, `mirror_fetcher`, `MirrorMatch` and `mirror_update_due`: a local copy of the AcoustID database, to name songs by their sound with no internet connection. See [specs/removable-drives.md](../specs/removable-drives.md) section 4.2 |
| `deckcast/library/track_match.hpp` | `parse_title`, `TitleParts`, `MixKind`, `EditKind`, `normalize_text`, `split_artists`, `compare_track`, `find_library_matches`, `match_guest_catalog`, `LibraryMatch`, `MatchKind`, `already_have`, `fingerprint_keys` and `compare_fingerprints`: find the tracks of one or more libraries that are the same as a song, or another edit or version of it. See [specs/removable-drives.md](../specs/removable-drives.md) section 4.1 |
| `deckcast/library/guest_drive.hpp` | `catalog_guest_drive`, `GuestCatalog`, `GuestFile`, `take_guest_file`, `import_guest_file` and `guest_session_folder`: the songs on a drive that a guest gives the DJ. See [specs/removable-drives.md](../specs/removable-drives.md) |
| `deckcast/library/song_requests.hpp` | `RequestStore`, `SongRequest`, `RequestState`, `RequestLimits`, `RequestReply` and `RequestAnswer`: the songs that guests and listeners request, with their votes. See "Song requests" |

## Open

`Library::open(config)` opens or makes the database and runs the schema migrations. All `dc_db` back ends have a schema: SQLite, MySQL and MariaDB, PostgreSQL, SQL Server and Firebird. A back end that is not in the build gives `unsupported`. A database that a newer program made gives `unsupported`.

On a server, the library makes its tables in the database of the configuration. Make an empty database for the library, with a UTF-8 character set (MySQL: `utf8mb4`; Firebird: `UTF8`).

`Library::open(config, origin)` and `Library::open(connection, origin)` also give the origin of the changes, for example `"ripper"`. Use the second form with `dc::db::open_profile()`, so that the program uses the shared database (see [db.md](db.md#shared-database)):

```cpp
auto profile = dc::db::find_profile();
auto connection = dc::db::open_profile(profile.value());
auto library = dc::library::Library::open(std::move(connection).value(), "ripper");
```

`connection()` gives the database connection. Use it for a transaction around many changes (see "Transactions").

## Shared database

The library is the module `library` of the database (`dc::library::module`). Its schema version is in `dc_module_version`, so the tables of other modules do not change it. A database of an older program has the version in `dc_schema_version`. The library starts from that version (`LegacyVersion::adopt`), so its steps do not run again.

Each change records a row in the change log of the database (see [db.md](db.md#change-log)), in the same transaction as the change. The module is `library`. The entities are:

| Entity | Changes |
| --- | --- |
| `track` | `insert`: `add_track()` and a new file of `scan_file()`. `update`: `update_track()` and a changed file of `scan_file()`. `remove`: `remove_track()`. |
| `playlist` | `insert`: `create_playlist()`. `update`: `rename_playlist()` and each change of the entries. `remove`: `remove_playlist()`. The change names the top playlist only: read the playlist tree again. |
| `crate` | `insert`: `create_crate()`. `update`: `rename_crate()`, `add_to_crate()` and `remove_from_crate()`. `remove`: `remove_crate()`, as for playlists. |
| `play_log` | `insert`: `record_play()`. The ID is the ID of the play. Read the program of the play with `history()`. |
| `play_stats` | `update`: `set_play_stats()`. The ID is the track. |

A function that fails records no change.

## Tracks

`Track` holds the file (path, size and time), the tags, the audio properties and the library data: rating (0 to 5), colour and date added. The play statistics are not in `Track`, because each program has its own (see "Play history").

| Function | Effect |
| --- | --- |
| `add_track()` | Adds a track. A path that is already in the library gives `conflict`. When `date_added_ms` is 0, it becomes now. |
| `update_track()` | Writes all the fields of a track. A missing ID gives `not_found`. |
| `remove_track()` | Removes a track, and its playlist entries, crate entries and play statistics. Its plays stay in the play log, with no track. |
| `find_track()`, `find_track_by_path()` | Give the track, or no value. |
| `track_count()` | Gives the number of tracks. |
| `scan_file()` | Adds a file, or reads its tags again when its size or time changed. The rating, colour, date added and play statistics stay. |

The library stores each path in a normal form: `lexically_normal()`, with "/" separators, in UTF-8. Thus `/music/./a.mp3` and `/music/a.mp3` are the same track. The library does not change the case of a path.

`file_mtime` is only for change detection. Its clock is the file-system clock, not the calendar.

## Fingerprints

`set_fingerprint(track, fingerprint)` keeps the acoustic fingerprint of a track (from `dc::analysis::fingerprint_file()`) and its search keys. A second call replaces it, and the removal of the track removes it. `fingerprint(track)` reads it, `remove_fingerprint(track)` removes it and `tracks_without_fingerprint(limit)` gives the tracks that a background job must still do.

`fingerprint_candidates(keys, limit)` gives the tracks that share the most keys with a query, with the number of keys that each shares. Make the query keys with `fingerprint_keys(items, 1)`: a query uses all items, so that it finds the stored keys at each alignment. Then `compare_fingerprints()` checks each candidate. `find_library_matches()` does all of this.

## Play history

Each DeckCast program has its own play history and its own play statistics. A play in one program does not change the history or the statistics of a different program. Thus a song that Air plays on air does not count as a play in Floor.

A program has a name with the rules of the `dc_db` module names: 1 to 100 characters of `a` to `z`, `0` to `9`, `.`, `_` and `-` (`is_valid_app()`). `dc::library::apps` has the names of the DeckCast programs: `air`, `floor`, `vox`, `roll`, `dub`, `label` and `keep`. `legacy` holds the plays of an older library whose source names no program.

| Function | Effect |
| --- | --- |
| `record_play(play)` | Adds a play of `play.app` to the play log and gives its ID. When the play has a track, it adds 1 to the play count of the track in that program and sets its last play. An older play does not move the last play back. |
| `history(query)` | Gives the plays of `query.app` from the newest to the oldest, at most `query.limit`. `since_ms` keeps only the plays at or after a time. `track` keeps only the plays of one track. |
| `play_stats(app, track)` | Gives the play count and the last play of a track in one program. A track that the program did not play gives 0 and no last play. |
| `set_play_stats(app, track, stats)` | Sets the statistics of a track in one program, for example from an import. The play log does not change. |
| `most_played(app, limit)` | Gives the tracks that one program played the most, with their statistics. |

`PlayRecord` has these fields:

- `app`: the program.
- `track`: the track, or no value for an item that is not in the library, for example a jingle or an advert.
- `played_at_ms`: the start of the play, in milliseconds since 1970.
- `source`: the deck or the input in the program, for example `deck1`. It can be empty.
- `title`, `artist`, `album`: the tags at the time of the play. When `track` has a value and `title` is empty, `record_play()` copies the tags of the track. Thus the history shows what played, also after the tags change or the track is removed.

A program that needs more data for each play (for example the item kind and the request data of Air) keeps it in a table of its own module, keyed to the ID of the play. Use `ON DELETE CASCADE` on that key.

Version 6 of the schema copies the plays of `play_history` to `play_log`. It gives each play a program from its source: `sam` and `air...` give `air`, `karma` and `vox...` give `vox`, `floor...` gives `floor`, and so on. A different source gives `legacy`. The statistics of each program come from the copied plays. The columns `track.play_count` and `track.last_played_ms` stay in the table, but the library does not read or write them.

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

## Cue points and beat grids

`set_cues(track, cues)` replaces all the cue points and loops of a track. `cues(track)` gives them in the order of their positions. A `Cue` has a kind, a pad (`slot`, from 0, or -1), a start, an end for a loop, a name and a colour (0xRRGGBB).

| `CueKind` | Use |
| --- | --- |
| `memory` | A stored position in the list of the track. |
| `hot` | A position on the pad `slot`. |
| `loop` | A stored loop from `start_ms` to `end_ms`, on the pad `slot` or on no pad (-1). |
| `fade_in`, `fade_out` | The fade positions of an automatic mix. |
| `load` | The position where a deck starts when it loads the track. |

`set_beat_grid(track, markers)` replaces the beat grid. Each `BeatMarker` is the position of a beat, the tempo from that beat to the next marker, and the number of the beat in its bar. A track with a constant tempo has one marker. Positions are in milliseconds from the start of the file, as `double`.

A change of the cues or the grid records an `update` of the track in the change log.

## Search

`search(text)` finds the tracks that contain all the words of the text, best matches first. Each word matches the start of a word in the title, artist, album, album artist, genre, composer, label, comment, grouping or key. Case and accents are ignored: "beyonce" finds "Beyoncé". Characters with a meaning in the search syntax (quotes, brackets, `*`, `-`, `AND`, `OR`, `NOT`) are only text. `SearchOptions::limit` sets the maximum number of results (default 200).

SQLite uses an FTS5 index, which triggers keep up to date. A change to a field that is not in the index, for example the rating, does not touch the index.

The server back ends have no search index. Each word must occur somewhere in one of the same fields (not only at the start of a word), and the results come in the order of artist and title. Case is ignored. Accents are ignored only where the collation of the server ignores them: the default collation of MariaDB does, the defaults of PostgreSQL, SQL Server and Firebird do not. PostgreSQL uses `ILIKE`, Firebird `CONTAINING`, and MySQL and SQL Server `LIKE` with their case-insensitive default collations. The search reads every row, which is fast enough for a DJ library of some 100,000 tracks.

## Song requests

`RequestStore` keeps the songs that guests request, with one vote for each guest and song. It uses the module `song_requests` of the database, so the schema version of the library does not change. A database can hold many lists. `RequestStore::open(config, list, origin)` opens one list, for example `floor`, and makes it when it is missing. Two programs that open the same list see the same requests.

| Function | Effect |
| --- | --- |
| `request(request, limits)` | Adds a request. When the song is in the list already, the request is a vote for it. |
| `vote(id, guest)`, `take_back_vote(id, guest)` | Add or remove the vote of a guest. They give `false` when nothing changes. |
| `votes_of(guest)` | Gives the open requests that have a vote of the guest. |
| `open_requests()` | Gives the requests that wait or are accepted. The one with the most votes is first, then the oldest one. |
| `requests_since(time)` | Gives all the requests from a time, for example for a report. |
| `set_state(id, state, now)` | Changes the state: `waiting`, `accepted`, `played` or `declined`. A played request stays played. |
| `track_played(track, now)` | Makes the open request of a track `played`. Call it when a track starts. |
| `set_takes_requests(on)` | Starts or stops the requests and the votes. |
| `remove_before(time)`, `remove_guest(guest)` | Remove requests with their votes. |

`request()` gives a `RequestReply`. Its answer is `added`, `voted`, `already`, `closed`, `too_many`, `played_recently` or `declined`. For the last three, `wait_ms` tells when the guest can try again.

`RequestLimits` holds the limits. `bind()` connects them to the settings of a program.

| Limit | Default |
| --- | --- |
| `songs` in `window_ms` | 1 song in 15 minutes for each guest. A vote does not count. |
| `again_ms` | A song that played or was declined can come back after 2 hours. |

The store has no rules about words, about which songs a guest can request, or about the person who approves a request. These rules are in the program.

Names and notes are personal data. Call `remove_before()` after each night, and `remove_guest()` when a person asks for it or when the program blocks a phone.

Each action that changes something records one `update` of the entity `requests` in the change log, with the ID of the list.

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

The SQLite schema is in `libs/library/src/schema_sqlite.cpp`, and the server schemas are in `libs/library/src/schema_servers.cpp`, as `dc_db` migrations. All schemas have the same tables and column names. The column names avoid words that MySQL, SQL Server or Firebird reserve (`musical_key`, `track_grouping`, `release_date`, `sort_order`).

Version 2 renames `position` to `sort_order` in SQLite, because Firebird reserves `POSITION`. The server schemas have `sort_order` from version 1, so their version 2 is empty. Version 3 adds the tables `cue_point` and `beat_marker` on all back ends. Version 4 adds `track_fingerprint` and `track_fingerprint_key`.

The servers limit the size of an index key, so some text columns have a maximum length:

| Back end | Limits |
| --- | --- |
| MySQL and MariaDB | `path`: 760 characters |
| SQL Server | `path`, `artist`, `album`: 850 characters |
| Firebird | `path`, `artist`, `album`, `album_artist`, `genre`, `composer`, `label`, `track_grouping`: 480 characters. `title`: 1000. `isrc`, `catalog_number`, `barcode`, `musical_key`, `release_date`: 100 |

A longer value gives `invalid_argument`. The path is case-sensitive on all back ends.

SQL Server does not permit a cascading delete through a key that refers to its own table. Thus `remove_playlist()` and `remove_crate()` remove the child rows first, on all back ends.

| Table | Contents |
| --- | --- |
| `track` | One row for each file |
| `track_fts` | The FTS5 search index of `track` (SQLite only) |
| `playlist`, `playlist_entry` | Playlists, folders and their ordered entries |
| `crate`, `crate_track` | Crates and their tracks |
| `play_log` | One row for each play: the program, the track (or NULL), the time, the source and a snapshot of the title, artist and album (version 5) |
| `play_stats` | The play count and the last play of each track in each program (version 5) |
| `play_history` | The plays of version 1 to 4. Version 6 copies them to `play_log` and does not write this table again |
| `cue_point` | Cue points and stored loops (version 3) |
| `beat_marker` | The beat grids (version 3) |
| `track_fingerprint` | The acoustic fingerprint of a track: the items as a BLOB of little-endian 32-bit values (version 4) |
| `track_fingerprint_key` | The search keys of the fingerprints: the top 20 bits of every sixth item (version 4) |
| `dc_module_version` | The schema versions of the modules (from `dc_db`) |
| `dc_change` | The change log (from `dc_db`) |

## Benchmarks

`dc_library_bench` measures `add_track()` in one transaction, a two-word search in 20,000 tracks and `find_track()`. For the play history, it measures `record_play()`, `history()` with a time limit (the start of Air: about 100 plays from a log of 200,000), `play_stats()` and `most_played()`. `add_track()` also writes one change log row, which adds about a quarter to its time. The library keeps the prepared statements of the frequent operations, so that it does not prepare them again for each call.

## Tests

The tests of tracks, playlists, crates and search run on each back end: SQLite in memory, and each server that a `DC_TEST_*` variable names (see [db.md](db.md#test-servers)). The set-up removes the library tables first. Use a database for tests only. The `dc_db` and `dc_library` tests have the ctest resource lock `database_servers`, so that they do not use a server at the same time.

## Not in this version

Smart crates (rule queries) and the analysis cache come in later PRs. [exchange.md](exchange.md) imports and exports the libraries of other programs.
