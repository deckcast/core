# Removable drives in a DJ set

This document specifies how a DeckCast program handles USB drives and memory cards during a set. A DJ connects and removes drives while music plays. A person in the audience can also give the DJ a drive with a song on it. The program must not stop, block the audio thread or lose a track because of a drive.

The parts are in core. Floor uses them first. Air, Vox and Keep can use them too.

| Part | Header | Library |
| --- | --- | --- |
| Drive list and drive watcher | `deckcast/base/drives.hpp` | `dc_base` |
| Known drives: mounts that go offline and come back | `deckcast/assets/removable.hpp` | `dc_assets` |
| Guest drives: catalog and copies | `deckcast/library/guest_drive.hpp` | `dc_library` |
| Songs that the libraries have already | `deckcast/library/track_match.hpp` | `dc_library` |
| Acoustic fingerprints | `deckcast/analysis/fingerprint.hpp` | `dc_analysis` |
| The AcoustID database on this computer | `deckcast/library/acoustid_mirror.hpp` | `dc_library` |
| Downloads to a file | `deckcast/net/http.hpp` (`HttpClient::download`) | `dc_net` |
| The AcoustID web service | `deckcast/net/acoustid.hpp` | `dc_net` |
| The AcoustID logo | `deckcast/ui/acoustid_logo.hpp` | `dc_ui` |
| Whole files in memory | `deckcast/base/file_bytes.hpp` | `dc_base` |
| Decode from memory | `deckcast/media/decoder.hpp` (`Decoder::open_memory`) | `dc_media` |
| Deck readers in memory | `deckcast/audio/file_reader.hpp` (`open_file_reader_in_memory`, `open_memory_reader`) | `dc_audio` |

## 1 Rules

1. A track on a deck does not depend on its drive. The program reads the whole file into memory when it loads the track on the deck, before the deck plays. The track then plays, seeks, loops and cues when the drive is removed, while the deck plays and while it waits to play.
2. A removed drive makes its tracks unavailable at once. The tracks stay in the library, with their cues, grids and history. They come back when the drive comes back, also at a different drive letter or mount point.
3. A removed drive never makes files missing in the asset store. This is the rule of [asset-storage.md](asset-storage.md) section 5.2.
4. The audio thread never waits for a drive. All drive work runs on worker threads.
5. The program only reads a guest drive. A guest can take the drive back without "eject" after the copies are done.

## 2 Drive watcher

`dc::fs::list_drives()` gives the mounted volumes: the root, the device, the label, the volume ID, the file system, the size, the free space, and if the drive is removable or read only. Network shares, optical discs, and pseudo and system file systems are not in the list.

| System | Mount table | Removable when |
| --- | --- | --- |
| Windows | The drive letters (`GetLogicalDrives`) | `DRIVE_REMOVABLE`, or the bus is USB, SD, MMC or FireWire. A USB hard disk is a fixed drive on the USB bus. |
| macOS | `getmntinfo()`, without `MNT_DONTBROWSE` volumes | Disk Arbitration: removable, ejectable or external media, or the USB or Secure Digital protocol |
| Linux | `/proc/self/mountinfo` | The disk is on USB, is a memory card (`mmcblk`), or its `removable` flag in sysfs is 1 |

`dc::DriveWatcher` reads the list on its thread at an interval (default 1 s) and calls the program with a `DriveChanges`: the drives that were added and the drives that were removed. The first call gives the drives that were connected before the program started, as added. A different volume at the same root (a different USB drive at `E:`) is a removal and an addition. By default the watcher ignores fixed disks. `poll_now()` asks for a read at once, for example after a system notification. A read that fails keeps the old list, and `last_error()` gives the error.

The callback runs on the thread of the watcher. Send the changes to the thread of the database. Do not call `stop()` in the callback.

## 3 Known drives

A known drive has the marker of a storage (`.deckcast-storage.json`, see [asset-storage.md](asset-storage.md) section 5) in its root or in a folder at its root, for example `E:\Music`. The program makes a drive known with `AssetStore::prepare_root()`.

When the watcher gives an added drive, call `attach_drive(store, host, root)`:

1. It reads the markers in the root and, by default, one folder level below it.
2. For each marker of a known storage, it moves the mount of the host to the folder of the marker when the root changed, and makes the mount online.
3. A marker of a storage that the database does not know (a drive that a different DeckCast computer prepared) adds a storage of kind `removable` with the UUID and the name of the marker, when `add_unknown` is true.
4. A drive with no marker gives an empty list. It is a guest drive (section 4).

When the watcher gives a removed drive, call `detach_drive(store, host, root)`. Each enabled mount of the host whose root is in the removed drive becomes offline at once. The replicas do not change.

Both functions write the mount states, which add a change of the entity `mount` to the change log. A library view reloads the availability of its tracks with `AssetStore::resolve_many()` when it sees the change. A track with no readable replica shows as unavailable, and a deck refuses to load it.

## 4 Guest drives

A guest drive has no marker. The program shows its audio files at once:

1. `catalog_guest_drive(root)` finds the audio files and reads their tags: title, artist, album, genre, key, tempo, length and format. It skips hidden and system folders and macOS `._` files. A file that is not audio stays in the catalog with an error. `read_tags = false` gives only the names and sizes, for a first view on a large drive.
2. The DJ picks the songs to keep. For each song, the program takes a copy:

| Target | Call | Use |
| --- | --- | --- |
| Memory | `read_file_bytes(file.path)`, then `open_memory_reader(bytes, name)` on a deck | Play the song now. The copy goes when the program stops. |
| Temporary folder | `take_guest_file(file, guest_session_folder(session))` | Keep the song for this set. |
| Library | `import_guest_file(library, file, folder)` | Keep the song. The track refers to the copy, never to the drive. |

`take_guest_file()` reads the whole file into memory, writes it to a `.part` file, reads it again to compare, and then renames it. A drive that is removed during the copy gives an error and leaves no file. `TakenFile::bytes` keeps the bytes in memory, so the program can also load the copy on a deck with no new read. An existing name gets a number: `Song (2).mp3`.

3. The program shows for each song if the connected libraries have it already (section 4.1).
4. The program runs the analysis of `dc_analysis` (tempo, beat grid, key, waveform) on the copies, not on the drive.
5. When the copies are done, no file is open on the drive. The program tells the DJ that the drive can go back to the guest.

### 4.1 Songs that the libraries have already

`match_guest_catalog(libraries, catalog)` compares each guest song with the tracks of one or more libraries, for example the library of this computer and the shared library of the venue. `find_library_matches()` does the same for one song. The candidates in each library are the tracks with the same ISRC, the tracks with the same file size, and the tracks that a search for the base title finds.

`parse_title()` splits a title into its base, its mix and its edit. A mix is a different track: a remix (with the name of the remixer), a live, acoustic, instrumental or a cappella version. An edit is the same track in a different length or content: extended, radio, clean or remastered. "Original Mix" and a title with no mix words are the same. Featured artists ("feat.", "ft.") count as artists.

| Kind | Rule | The DJ has the song |
| --- | --- | --- |
| `same_file` | Same file size and same SHA-256 | Yes |
| `same_recording` | Same ISRC, or the same base title, artist, mix and edit, and lengths within 3 s | Yes |
| `other_edit` | Same base title, artist and mix, but a different edit or length | No: offer it as an edit |
| `different_version` | Same base title and artist, different mix: a remix and the original, or two remixes | No: it is a different track |
| `similar` | Titles that share most words, and the same artist | No: show it as a hint |

`already_have(matches)` is true only for `same_file` and `same_recording`. A remix of a song that the library has is a new track.

Tags can be wrong or empty. Thus the match also compares the sound, with acoustic fingerprints:

1. `catalog_guest_drive()` makes the fingerprint of each song when `GuestScanOptions::fingerprint` is set. Use `dc::analysis::fingerprint_file()` for it. The fingerprint uses the first 120 s of the song (`FingerprintOptions::max_seconds`).
2. `Library::set_fingerprint()` keeps the fingerprint of a track, and keys for the search. A background job can find the tracks with no fingerprint with `tracks_without_fingerprint()`.
3. `find_library_matches()` adds the tracks that share fingerprint keys with the song (`fingerprint_candidates()`) to the candidates. `compare_fingerprints()` aligns the two fingerprints and gives the coverage: the part of the shorter fingerprint that has the same sound.

| Coverage | Lengths | Result |
| --- | --- | --- |
| 0.7 or more (`MatchOptions::fingerprint_same`) | Within 3 s | `same_recording`, also when the tags are different |
| 0.7 or more | Different | `other_edit` |
| 0.3 to 0.7 (`MatchOptions::fingerprint_shared`) | Any | `other_edit`, except when the tags give `different_version` (a remix can use the same parts) |
| Less than 0.3 | Any | A tag result of `same_recording` or `other_edit` becomes `different_version` |

`LibraryMatch::audio_coverage` gives the coverage, or -1 when one of the two has no fingerprint. The fingerprints come from Chromaprint, the library of the AcoustID project. A build with `DC_WITH_CHROMAPRINT=OFF` has no fingerprints (`has_fingerprints()` is false), and the match uses only the tags and the hashes.

### 4.2 The AcoustID database on this computer

A guest song that no library has can still have a name: AcoustID has about 100 million fingerprints of songs, with their MusicBrainz IDs, titles and artists. `AcoustIdMirror` keeps a copy of this database in a folder, so the lookup works with no internet connection, for example in a club.

AcoustID publishes the changes of each day as six gzip JSON Lines files at `https://data.acoustid.org/YYYY/YYYY-MM/`, with an `index.json` in each month folder. The files from 2011 to now make the full database.

| Table | Contents | Size of one day (December 2026) |
| --- | --- | --- |
| `fingerprint` | The fingerprint items and the length | 50 to 125 MB |
| `meta` | Titles, artists and albums that users sent | 1 to 3 MB |
| `track` | The AcoustID of each track | 0.4 to 0.7 MB |
| `track_fingerprint` | The fingerprints of each track | 0.2 to 0.4 MB |
| `track_mbid` | The MusicBrainz recording IDs of each track | 0.2 to 0.4 MB |
| `track_meta` | The titles of each track | 0.7 to 1.4 MB |

The full history is about 424 GB of gzip files (408 GB of fingerprints), and 2026 alone is about 23 GB. The copy needs about 1.3 times the gzip size on disk. Thus a full copy is for a host with a large disk, for example the Keep server or a NAS. A DJ laptop can keep a copy from a later day (`since`).

#### Settings menu

The settings menu of each program that has a library (Floor first) has an "AcoustID database" page. The page reads and writes `AcoustIdMirrorSettings` with `parse_mirror_settings()` and `mirror_settings_json()`.

| Control | Setting or call |
| --- | --- |
| "Keep a copy of the AcoustID database" switch | `enabled`. Off by default |
| Folder, with a "Choose" button | `folder` |
| "Songs from": all, or a day | `since`. Empty is all, from 2011-08-01 |
| "Update every" hours | `update_every_hours` (24) |
| "Keep free on the disk" | `keep_free_bytes` (10 GiB) |
| Size line: "Download 23 GB, about 30 GB on disk" | `plan_mirror_sync()`: `download_bytes` and `estimated_disk_bytes`. The page shows it before the first download |
| State line: "1,234 files, up to 2026-12-12, updated 3 h ago, 28 GB" | `AcoustIdMirror::status()` |
| "Update now" and "Stop" buttons, progress bar with the file name | `sync_mirror()` with a progress function; "Stop" makes the function return false |
| "Look up songs online" switch | `online_lookup`. On by default (section 4.3) |
| "AcoustID account": "Connect" button, state line, "Disconnect" button | `user_key`. Section 4.3 gives the connect steps |
| "Application key" (advanced) | `app_key`. Empty uses the key of the program |
| Licence line | "Data from AcoustID (acoustid.org), CC BY-SA 3.0" |

The program runs the sync on a worker thread, never on the UI thread or the audio thread. At start and then each hour it calls `mirror_update_due()`, and it starts a sync when the result is true. A sync that stops (the "Stop" button, the end of the program, a network failure or a full disk) keeps the files that are done. The next sync continues at the next file. A partial download continues from its `.part` file.

#### Sync

1. `plan_mirror_sync(mirror, fetcher, settings, utc_today())` reads the `index.json` of each month from the first day of the settings, or from the last day in the copy, to today. A month with no index is not an error. It gives the files that the copy does not have, in order: by day, then in the table order above.
2. `sync_mirror(mirror, fetcher, settings, plan, progress)` checks the free space, downloads each file to `downloads/` in the folder, adds it to `acoustid.sqlite` in one transaction, and removes the download. A line that is not valid JSON is left out and counted (`bad_lines`).
3. `mirror_fetcher(user_agent)` gives the downloads with libcurl (`HttpClient::download()` of `dc_net`). A test or a program can give its own `MirrorFetcher`.

#### Lookup

`identify(items)` finds the tracks with the same sound as a fingerprint from `dc::analysis::fingerprint_file()`. The copy keeps the top 20 bits of every 16th item as search keys. The query uses all items, takes the 20 fingerprints that share the most keys, and compares each in full with `compare_fingerprints()`. A coverage of 0.5 or more is a match. Each match gives the AcoustID, the MusicBrainz recording IDs (most sent first, not the disabled ones), and the title, artist and album that most users sent.

The guest drive panel calls `identify()` for each song that has no match in the libraries, and shows the title as a hint: "AcoustID: Night Owl, Deep Night". The DJ can then search for the track in a store or in MusicBrainz with the MusicBrainz ID.

#### Licence

The AcoustID data has the Creative Commons Attribution-ShareAlike 3.0 licence, except the links between AcoustIDs and MusicBrainz IDs, which are CC0. The program must name AcoustID as the source where it shows the data, and a copy that the program gives to others has the same licence. The program does not send the copy to others. Check the terms at acoustid.org before the commercial release.

### 4.3 The AcoustID web service

With internet, the program finds a guest song at the AcoustID web service, and needs no copy of the database. `dc::net::AcoustIdClient::lookup(fingerprint, duration_s)` sends the fingerprint in its text form (`dc::analysis::acoustid_text()`) and the length of the file. It gives the AcoustID tracks best first (`score`, 0 to 1), with their MusicBrainz recordings: the ID, title, artists, length and albums.

The order of the lookups for a song that no library has:

1. When `online_lookup` is on and the computer has internet: the web service. Use the result with the best score of 0.5 or more.
2. When the web service fails with `io` (no internet), or with `unsupported` (no connected account): the local copy (`AcoustIdMirror::identify()`, section 4.2), when it is on.
3. Otherwise the song has no name from AcoustID. The panel shows the tags of the file.

#### Keys

Each request has two keys, which the client sends in the headers `Acoustid-App-Key` and `Acoustid-User-Key`, never in the URL.

| Key | Owner | Where it comes from |
| --- | --- | --- |
| Application key | The program | The developer registers the program at acoustid.org once. The release build gets the key from the environment variable `DECKCAST_ACOUSTID_API_KEY` (see below). A setting (`app_key`) can replace it |
| User key | The DJ | The DJ connects an AcoustID account once, on the settings page. Never ship a user key |

The build reads `DECKCAST_ACOUSTID_API_KEY` when CMake configures `dc_net`, and writes the key to a generated source file in the build folder; `program_acoustid_key()` gives it, and `acoustid_app_key(settings.app_key)` gives the key to use. The key is not in the CMake cache or the source tree. A build without the variable has no key: the online lookup is then off, and the local copy still works. The DeckCast organisation keeps the key as the GitHub secret `DECKCAST_ACOUSTID_API_KEY`. A release job of a product sets it for the configure step:

```yaml
- name: Configure
  env:
    DECKCAST_ACOUSTID_API_KEY: ${{ secrets.DECKCAST_ACOUSTID_API_KEY }}
  run: cmake --preset release
```

Pull requests from forks get no secrets, so their builds have no key. The key is in the program file, as AcoustID expects for an application key; it is not a password. A new key needs a new configure step (`cmake --fresh` or a new build folder).

AcoustID needs the user key for each lookup from 1 January 2027. A lookup without a key, or with a wrong one, fails with `unsupported`, and `acoustid_needs_user(error)` is true. The program then shows "Connect your AcoustID account" on the guest drive panel and on the settings page.

#### Connect the account

1. The DJ clicks "Connect". The program calls `request_link(computer name)` and gets a new user key, a short code (for example `WT14-9E3S`) and an address.
2. The page shows the code and the address `acoustid.org/link` (`acoustid_link_page`), and a button that opens the `url` of the link in the browser. The DJ approves on a phone or on this computer, with a free AcoustID account.
3. The program calls `link_status(user key)` every 5 seconds. `pending` continues until the time in `expires`. `approved` saves the key in `user_key`. `declined`, `expired`, `revoked` and `unknown` remove the key and show "Connect" again.
4. When a lookup later gives `acoustid_needs_user()`, the program checks the key with `link_status()`. A key that was not used for a year expires, and the DJ can disconnect the program on the AcoustID website.

#### Branding

AcoustID asks for no special branding, but the program names it everywhere its data shows:

| Place | What the program shows |
| --- | --- |
| The "AcoustID account" part of the settings page | The AcoustID logo (`dc::ui::AcoustIdLogo`, 24 px high) at the top, as a link to `acoustid_website`. Then "Connect DeckCast to your free AcoustID account to name songs from guest drives." |
| The connect step | The logo, the code in large letters, "Go to acoustid.org/link and type this code", the "Open in browser" button, and the time left until `expires` |
| A connected account | "Connected to AcoustID" with the logo, a "Disconnect" button (removes `user_key`), and a link "Manage on AcoustID" to `acoustid_apps_page` |
| A song name from AcoustID on the guest drive panel | A small logo (12 px) next to the name, and the tooltip `acoustid_credit` |
| The About box, "Open source libraries" | The AcoustID logo (MIT) and the AcoustID data (CC BY-SA 3.0) |

`draw_acoustid_logo()` draws the logo with vectors at any size. In dark mode the letters "Acoust" are cream (`acoustid_text_color()`), so they can be read on dark backgrounds; "id" stays AcoustID red (`acoustid_red`). The logo comes from the AcoustID server source (MIT); the About box lists it. The program never puts the logo on its own icons, and never says that AcoustID endorses DeckCast.

#### Limits

The client sends at most 3 requests each second (`AcoustIdOptions::interval`). A refusal for the rate limit (status 429) gets a longer wait each time, and then gives `conflict`. A guest drive with 30 songs takes about 10 s. The program looks up the songs on a worker thread, in the order of the list, and shows each name when it comes.

The data of the web service has the same licence as the database (section 4.2). Read the terms of the service at acoustid.org before the commercial release: a commercial program can need a paid plan.

## 5 Decks

Load each track on a deck with `open_file_reader_in_memory(path, rate, channels)` on a worker thread. The function reads the whole file with `read_file_bytes()` and decodes it from memory with `Decoder::open_memory()`. The decoder does no file I/O after this.

The memory is the size of the file, not of the decoded audio: about 10 MB for a 6-minute MP3 and about 40 MB for a FLAC file. `ReadFileOptions::max_bytes` (default 2 GiB) sets a limit. A file larger than the limit gives `unsupported`; the program can then use `open_file_reader()` and stream from the drive. A streamed track plays to the end of its read-ahead buffer when its drive is removed, and the player then gives `last_error()`.

The read takes the time of one copy of the file, for example 0.3 s for 10 MB on a USB 2 drive. Do not call it on the UI thread.

## 6 Tests and benchmarks

| Test | What it proves |
| --- | --- |
| `Drives.*` (`dc_base`) | The mount table parser, the path compare, the list compare, and a watcher that gives an insertion and a removal and keeps its list when a read fails |
| `Removable.*` (`dc_assets`, all back ends) | A drive removed and connected again at a new root: offline, then online at the new root, and the replica stays present. Storages in a folder, unknown storages, guest drives and disabled mounts |
| `TrackMatch.*` (`dc_library`) | The title parser, remixes as different versions, other edits, ISRC forms, the hash compare, and matches across two libraries |
| `Fingerprints.*`, `FingerprintStore.*` (`dc_library`) | The alignment and coverage of two fingerprints, the store and search of fingerprints on each back end, and a sound match that wins over wrong tags |
| `AcoustIdMirror.*` (`dc_library`) | The settings, the month index, a sync and a lookup by sound with the title and MusicBrainz ID, a stop and a continue, a file that is added only once, and a missing file |
| `AcoustIdLogo.*` (`dc_ui`) | The logo fills its box in the middle, with the text color and the red of "id" in both modes, and the widget size |
| `AcoustId.*` (`dc_net`) | A lookup with the keys in headers and the results best first, the error codes of the service, the connect flow with a code and the key states |
| `CurlDownload.*` (`dc_net`) | Downloads to a file, a resume of a `.part` file, a server that ignores the range, a missing file and a stop |
| `Fingerprint.*` (`dc_analysis`) | The same audio gives the same fingerprint, and a WAV and an MP3 of the same song agree |
| `GuestDrive.*` (`dc_library`) | The catalog, its limits, copies after the drive goes back, a drive removed before the copy, and an import to the library |
| `FileReader.InMemoryPlaysAfterFileIsRemoved` (`dc_audio`) | A track loaded on a deck plays and seeks after its file is removed |
| `DecoderMemory.*` (`dc_media`) | Decode from memory gives the samples of the file, also after the file is removed |
| `FileBytes.*` (`dc_base`) | Whole reads, the size limit, a missing file and the cancel flag |

| Benchmark | Library | Path |
| --- | --- | --- |
| `BM_ParseMountinfo`, `BM_DiffDrives` | `dc_base` | Each read of the watcher |
| `BM_DetachAttachDrive` | `dc_assets` | Each drive event, in a store with 10,000 files |
| `BM_CatalogGuestDrive` | `dc_library` | The catalog of 200 songs, with and without tags |
| `BM_ParseTitle`, `BM_MatchGuestSong` | `dc_library` | The match of one guest song in two libraries of 10,000 tracks |
| `BM_CompareFingerprints`, `BM_FingerprintCandidates` | `dc_library` | The sound compare of one candidate, and the key search in 1,000 and 10,000 fingerprints |
| `BM_ParseAcoustIdLookup` | `dc_net` | The response of one online lookup with 10 results |
| `BM_MirrorApplyFingerprints`, `BM_MirrorIdentify` | `dc_library` | The sync of 1,000 AcoustID fingerprints, and a lookup in a copy with 20,000 fingerprints |
| `BM_FingerprintAudio` | `dc_analysis` | The fingerprint of 10 s of audio |
| `BM_ReadFileBytes` | `dc_base` | A deck load into memory (10 MiB and 50 MiB) |
| `BM_DecodeFile`, `BM_DecodeMemory` | `dc_media` | Decode from memory must not be slower than decode from a file |
