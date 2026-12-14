# dc_exchange

`dc_exchange` is layer 3 of core. It imports the libraries of other programs into a `dc_library` `Library`, and exports a `Library` in their formats. Thus a DJ or a station can move to DeckCast and back. It uses `dc_library` and pugixml.

These functions are not for the audio thread, because they read and write files and the database.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/exchange/exchange.hpp` | `ImportOptions`, `ExportOptions`, `Report`, `PathPrefix` and `map_path()` |
| `deckcast/exchange/playlist_file.hpp` | M3U, M3U8 and PLS playlist files |
| `deckcast/exchange/rekordbox.hpp` | The rekordbox XML collection |
| `deckcast/exchange/serato.hpp` | The Serato `database V2` and crate files |
| `deckcast/exchange/sam_broadcaster.hpp` | The database of SAM Broadcaster |
| `deckcast/exchange/karma.hpp` | The database and playlist files of Karma |
| `deckcast/exchange/mp3tag.hpp` | The CSV files of Mp3tag |
| `deckcast/exchange/eac.hpp` | The extraction logs and CUE sheets of EAC and Ripper |

## Formats

| Format | Import | Export | Programs |
| --- | --- | --- | --- |
| M3U, M3U8, PLS | One playlist | One playlist | Almost all music programs |
| rekordbox XML (`DJ_PLAYLISTS`) | Tracks, ratings, colours, beat grids, cue points, loops, playlists and folders | The same | rekordbox, and many DJ programs that read its XML |
| Serato `_Serato_` folder | Tracks of `database V2`, crates and sub-crates | Crates (and playlists as crates) | Serato DJ |
| SAM Broadcaster database | Songs, categories and play history | No | SAM Broadcaster (for Air) |
| Karma `KDB.mdb` | Songs, categories and play history | No | Karma (for Vox) |
| Karma playlist (`.kpl`) | One playlist | One playlist | Karma (for Vox) |
| Mp3tag CSV | Tracks with their tags | Tracks with their tags | Mp3tag (for Label) |
| EAC rip folder (`.log` and `.cue`) | The tracks of the rip with their tags | A playlist as a CUE sheet | Exact Audio Copy (for Ripper) |

Not in this version: the binary rekordbox database (`master.db`) and its device export (`export.pdb`), the cue points of Serato (they are in the tags of the audio files: `dc_tags` reads them, refer to [tags.md](tags.md)), the iTunes library XML, and Traktor.

## Tracks

An importer finds a track by its path. When the library has the path, the track gets the imported tags, rating and colour (`ImportOptions::update_existing`). The date added and the play statistics of the library stay. When the library does not have the path, the importer adds the track with the data of the source. It does not read the file. Use `Library::scan_file()` later to read the tags of the file.

Paths that come from a different computer need a path map. `ImportOptions::path_prefixes` changes the start of each path; the first match is used, and case counts:

```cpp
dc::exchange::ImportOptions options;
options.path_prefixes.push_back({"C:/Users/dj/Music/", "/home/dj/Music/"});
auto report = dc::exchange::import_rekordbox_xml(*library, "rekordbox.xml", options);
```

`ExportOptions::path_prefixes` does the same for an export.

An import is one transaction. When it fails, the library does not change. When the caller has a transaction open on `Library::connection()`, the import uses it.

`Report` tells what was done: tracks added, updated and written, playlists, crates, tracks with cues, and warnings. A warning is a problem that did not stop the work, for example a playlist entry with an unknown track.

## Playlist files

- `read_playlist()` gives the entries of a file. The format comes from the extension (`.m3u`, `.m3u8` or `.pls`, any case).
- M3U8 is UTF-8. M3U is UTF-8 when its bytes are valid UTF-8, otherwise Latin-1. A UTF-8 byte order mark is ignored.
- `#EXTINF:<seconds>,<title>` gives the length and the title of the next entry. `#PLAYLIST:` gives the name. Other lines that start with `#` are comments.
- A relative path is relative to the folder of the playlist file. `\` is a separator, as in playlists from Windows. A `file://` URL becomes a path. A different URL, for example a stream, stays as it is.
- `write_playlist()` writes extended M3U (UTF-8 for both extensions) or PLS version 2. With `relative` true, paths below the folder of the file are relative.
- `import_playlist()` makes a new playlist with the name of the file. `export_playlist()` writes a playlist of the library, with "artist - title" as the title of each entry.

## rekordbox XML

rekordbox writes the XML with "File > Export Collection in xml format", and reads it in the "rekordbox xml" view of its tree.

| XML | Library |
| --- | --- |
| `TRACK` `Name`, `Artist`, `Composer`, `Album`, `Grouping`, `Genre`, `Comments`, `Label`, `Tonality` | The text fields. `Tonality` is the key. |
| `TotalTime` (s), `Size`, `BitRate`, `SampleRate`, `AverageBpm`, `TrackNumber`, `DiscNumber`, `Year` | The numbers. |
| `Rating` 0, 51, 102, 153, 204, 255 | 0 to 5 stars. |
| `Colour` `0xRRGGBB` | The colour. |
| `DateAdded` `YYYY-MM-DD` | The date added (midnight UTC) of a new track. |
| `PlayCount` | The play count of Floor (`rekordbox_stats_app`), when it is higher than the count in the library. The export writes the play count of Floor. |
| `Location` `file://localhost/...` | The path. |
| `TEMPO` `Inizio` (s), `Bpm`, `Battito` | A beat marker. |
| `POSITION_MARK` `Type` 0, `Num` -1 | A memory cue. |
| `POSITION_MARK` `Type` 0, `Num` 0 to 7 | Hot cue A to H (`slot` 0 to 7). |
| `POSITION_MARK` `Type` 4, `End` | A loop. `Num` -1 gives a loop on no pad. |
| `POSITION_MARK` `Type` 1, 2, 3 | Fade-in, fade-out and load. |
| `POSITION_MARK` `Red`, `Green`, `Blue` | The colour of the cue. |
| `NODE` `Type` 0 / 1 | A playlist folder / a playlist. `KeyType` 0 names tracks by `TrackID`, 1 by `Location`. |

When a track has cues or a grid in the XML, they replace those in the library (`ImportOptions::import_cues`). An import makes new playlists each time. The export writes the date added to the day, and the length in whole seconds, as rekordbox does. Crates are not in the format.

## Serato

The `_Serato_` folder is in the music folder of the user, or at the root of an external drive. `database V2` holds the tracks, and `Subcrates/*.crate` the crates. Both are records: a 4-byte tag, a 32-bit big-endian length and the data. The first letter of a tag gives the type: `t`, `p` and `v` are UTF-16BE text, `u` a 32-bit integer, `s` a 16-bit integer, `b` one byte, `o` and `r` more records. `parse_serato_records()` and `format_serato_records()` read and write them.

- A path in the files is relative to the root of the drive of the `_Serato_` folder: `Users/dj/Music/a.mp3`. `serato_volume_root()` gives that root (`/` or `C:/`). Give a different root for a `_Serato_` folder that is not on the same drive as the music.
- A sub-crate has the names of its parents in its file name, with `%%` between them: `House%%Deep.crate`. An import makes the crates that the library does not have, and adds the tracks to the crates that it has (the same name in the same parent).
- An import reads `pfil` (path), `tsng`, `tart`, `talb`, `tgen`, `tcom`, `tgrp`, `tlbl`, `tcmp`, `tkey`, `ttyr`, `tlen`, `tbpm`, `tbit`, `tsmp` and `uadd` (date added).
- `export_serato_crates()` writes one crate file for each crate, and for each playlist when `playlists` is true. A file of the same name is replaced. It does not change `database V2`: Serato adds the tracks of a crate when it opens it. A track that is not on the drive of the folder is left out, with a warning.

## SAM Broadcaster

SAM Broadcaster keeps its library on a database server: MySQL, MariaDB, PostgreSQL, SQL Server or Firebird. Open that database with `dc_db` (see [db.md](db.md)), then import it. The import reads the SAM tables and does not change them.

```cpp
dc::db::Config sam;
sam.backend = dc::db::Backend::mysql;
sam.host = "studio-pc";
sam.database = "SAMDB";
sam.user = "root";
auto connection = dc::db::Connection::open(sam);
dc::exchange::ImportOptions options;
options.path_prefixes.push_back({"D:/Music/", "/srv/music/"});
auto report = dc::exchange::import_sam_broadcaster(*library, *connection.value(), options);
```

| SAM | Library |
| --- | --- |
| `songlist` `filename` | The path. A Windows path gets "/" separators, so that a path map can match it: `D:\Music\a.mp3` is `D:/Music/a.mp3`. |
| `songlist` `duration` (ms), `artist`, `title`, `album`, `albumyear`, `genre`, `label`, `composer`, `ISRC`, `UPC`, `catalog`, `trackno`, `info`, `bpm`, `rating` | The tags. `UPC` is the barcode, `catalog` the catalogue number, `info` the comment. |
| `songlist` `count_played` | The play count of Air (`sam_stats_app`), when it is higher than the count from the history. |
| `category`, `categorylist` | Crates, in the tree of `parentID`. A crate with the same name in the same parent is used again. |
| `historylist` `date_played` (local time) | A play of Air with the source `sam`. A second import adds only the plays after the newest play of Air with that source. |

The queue (`queuelist`), the song types (`songtype`: song, jingle, advert and others) and the play limits are not in the library. They come with the tables of Air.

## Karma

Karma is a karaoke show program for Windows. It keeps its data in `Documents\Karaosoft Data` (`karma_data_folder()`):

- `KDB.mdb`: a Microsoft Access database with the tables `Media`, `MediaFolders`, `MediaCategories`, `Singers`, `SingerHistory` and `FillerHistory`.
- `Playlists\*.kpl`: playlists, as .NET DataSet XML.
- `Singer Lists\*.ksl`: singer lists.

Only the Microsoft Access driver of Windows can read `KDB.mdb`. Thus the import has two steps:

1. `read_karma_database()` runs a PowerShell script (`karma_export_script()`) with the 32-bit Windows PowerShell. The script reads the tables and writes a table dump. On other systems, the function gives `ErrorCode::unsupported`. To import on a different computer, run the script on the Karma computer and copy the dump.
2. `import_karma()` adds the tables to the library. `parse_karma_tables()` reads a dump file.

```cpp
auto folder = dc::exchange::karma_data_folder();
auto tables = dc::exchange::read_karma_database(*folder / "KDB.mdb");
dc::exchange::ImportOptions options;
options.path_prefixes.push_back({"D:/Karaoke/", "/srv/karaoke/"});
auto report = dc::exchange::import_karma(*library, tables.value(), options);
```

The table dump has one line `#TABLE`, the table name and the column names for each table, then one line for each row. A tab separates the fields. A tab, CR or LF in a value is a space. Dates are `YYYY-MM-DDTHH:MM:SS` in local time.

| Karma | Library |
| --- | --- |
| `Media` `Path` | The path. A Windows path gets "/" separators, so that a path map can match it. |
| `Media` `Title`, `Artist`, `DiscID` | The title, the artist and the catalogue number. |
| `MediaCategories`, `Media` `MediaCategory` | A crate at the top level for each category, with its songs. A crate with the same name is used again. |
| `SingerHistory` and `FillerHistory` `TimeStamp`, `MediaPath` | A play of Vox (`karma_stats_app`) with the source `karma`. A second import adds only the plays after the newest play of Vox with that source. |

`import_karma_playlist()` reads a `.kpl` file into a playlist with the name of the file. `export_karma_playlist()` writes a playlist as a `.kpl` file that Karma can open. A path with a drive letter gets backslashes again. Each `dtPlayList` record has `Place`, `Singer`, `Path`, `Title`, `Artist`, `DiscID`, `Time` (s), `TimeMS` (`MM:SS`), `AP` (auto play), `Pitch`, `Tempo`, `StartPoint` and `EndPoint`.

The singers, the singer lists, the media folders and the show (`DataShow.xml`) are not in the library. They come with the tables of Vox.

## Mp3tag

Mp3tag keeps no library: the tags are in the files. Its "Export" command writes a list of files with their tags, and its "Text file - Tag" converter reads one. Thus a CSV file moves tags between Mp3tag and the library.

- `import_mp3tag_csv()` reads a CSV file and adds each track, or copies its tags into the track with the same path.
- `export_mp3tag_csv()` writes tracks of the library as a CSV file.
- `mp3tag_export_template()` gives an export configuration for Mp3tag. Save it as `DeckCast.mte` in `%APPDATA%\Mp3tag\export`. It writes all the columns that the import knows. The default `csv` configuration of Mp3tag also works.

The first line of the file gives the column names, as Mp3tag names its fields. Case, spaces, `_` and `%` do not count. The separator is the one of `;`, `,` and tab that the first line has most often. A field in double quotes can hold separators, line ends and doubled quotes. The file can be UTF-8, UTF-16 with a byte order mark, or Latin-1.

| Column | Library |
| --- | --- |
| `Title`, `Artist`, `Album`, `Album Artist` (or `Band`), `Genre`, `Composer`, `Comment` | The text fields. |
| `Year` (or `Date`) | The date, as written. |
| `Track`, `Disc` (or `Discnumber`) | The number and the total: `3` or `3/12`. |
| `Publisher` (or `Label`), `ISRC`, `Catalog Number`, `Barcode` (or `UPC`), `Initial Key`, `BPM` | The release fields, the key and the tempo. |
| `Length` | The length: `m:ss`, `h:mm:ss` or seconds. |
| `Path` | The file. When the file has a `Filename` column, `Path` (or `Folderpath`) is the folder, as in the default `csv` configuration. |

The export writes the columns `Title;Artist;Album;Album Artist;Track;Disc;Year;Genre;Composer;Comment;Publisher;ISRC;Catalog Number;Barcode;Initial Key;BPM;Length;Path`, with a UTF-8 byte order mark and CRLF line ends. A path with a drive letter gets backslashes.

## EAC

Exact Audio Copy (EAC) keeps no library. For each CD, it writes the audio files, an extraction log (`.log`) and a CUE sheet (`.cue`) into one folder. Ripper writes the same two files.

`import_eac_rip()` reads the log and the CUE sheet, and adds the tracks of the rip to the library:

1. The CUE sheet is the `.cue` file with the name of the log. When it does not exist, it is the only `.cue` file in the folder. Without a CUE sheet, the album comes from the log and the titles from the file names. The report then has a warning.
2. A track file is the file that the log names, in the folder of the log. When EAC compressed the WAV file, the log still names the WAV file. Then the import uses the file with the same name and an audio extension: `.flac`, `.wav`, `.mp3`, `.m4a`, `.ogg`, `.opus`, `.ape`, `.wv`, `.tta` or `.aiff`. A track without a file gets a warning.
3. A range rip (one file for the CD) gives `ErrorCode::unsupported`, because the library has one file for each track.

```cpp
auto report = dc::exchange::import_eac_rip(*library, "/music/Band/Album/Album.log");
```

| Rip | Library |
| --- | --- |
| CUE `TITLE` (or the log line "Artist / Album") | The album. |
| CUE `PERFORMER` of the disc (or the log line) | The album artist, and the artist of a track without its own `PERFORMER`. |
| CUE `TRACK` `TITLE`, `PERFORMER`, `SONGWRITER`, `ISRC` | The title, the artist, the composer and the ISRC. |
| CUE `CATALOG`, `REM DATE`, `REM GENRE` | The barcode, the date and the genre. |
| Log `Track` number, the number of tracks | The track number and the track total. |

`parse_eac_log()` also gives the drive, the read offset, and for each track the peak level, the test and copy CRCs, the AccurateRip confidence and "Copy OK". These rip results are not in the library. They come with the tables of Ripper. The parser reads logs in English only.

`export_cue_sheet()` writes a playlist as a CUE sheet with one `FILE` for each track: EAC can use it to write a CD. The playlist name is the album `TITLE`. When all the tracks have the same album artist, it is the album `PERFORMER`. A CD has at most 99 tracks.

## Benchmarks

`dc_exchange_bench` measures the import and the export of 1000 rekordbox tracks with grids and cues, the parse of a Serato database of 10,000 tracks, the import of a SAM database of 1000 songs with 2000 plays, the parse and the import of a Karma table dump of 1000 songs with 2000 plays, the parse of an Mp3tag CSV file of 5000 files, the parse of an EAC log and CUE sheet of 99 tracks, and the parse of an M3U8 file of 5000 entries.

## Tests

`dc_exchange_tests` uses a library in memory and files in the temporary folder. The SAM Broadcaster test also runs with the SAM tables on each test server that a `DC_TEST_*` variable names (see [db.md](db.md#test-servers)). The Karma test reads a sample table dump and `.kpl` files. The Mp3tag test reads the default export (UTF-16) and quoted fields. The EAC test imports a rip folder with FLAC files. The rekordbox and Serato tests also export, import the result into a new library and compare the two libraries.
