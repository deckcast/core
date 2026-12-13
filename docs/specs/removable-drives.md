# Removable drives in a DJ set

This document specifies how a DeckCast program handles USB drives and memory cards during a set. A DJ connects and removes drives while music plays. A person in the audience can also give the DJ a drive with a song on it. The program must not stop, block the audio thread or lose a track because of a drive.

The parts are in core. Floor uses them first. Air, Vox and Keep can use them too.

| Part | Header | Library |
| --- | --- | --- |
| Drive list and drive watcher | `deckcast/fs/drives.hpp` | `dc_fs` |
| Known drives: mounts that go offline and come back | `deckcast/assets/removable.hpp` | `dc_assets` |
| Guest drives: catalog and copies | `deckcast/library/guest_drive.hpp` | `dc_library` |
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

`dc::fs::DriveWatcher` reads the list on its thread at an interval (default 1 s) and calls the program with a `DriveChanges`: the drives that were added and the drives that were removed. The first call gives the drives that were connected before the program started, as added. A different volume at the same root (a different USB drive at `E:`) is a removal and an addition. By default the watcher ignores fixed disks. `poll_now()` asks for a read at once, for example after a system notification. A read that fails keeps the old list, and `last_error()` gives the error.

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

## 5 Decks

Load each track on a deck with `open_file_reader_in_memory(path, rate, channels)` on a worker thread. The function reads the whole file with `read_file_bytes()` and decodes it from memory with `Decoder::open_memory()`. The decoder does no file I/O after this.

The memory is the size of the file, not of the decoded audio: about 10 MB for a 6-minute MP3 and about 40 MB for a FLAC file. `ReadFileOptions::max_bytes` (default 2 GiB) sets a limit. A file larger than the limit gives `unsupported`; the program can then use `open_file_reader()` and stream from the drive. A streamed track plays to the end of its read-ahead buffer when its drive is removed, and the player then gives `last_error()`.

The read takes the time of one copy of the file, for example 0.3 s for 10 MB on a USB 2 drive. Do not call it on the UI thread.

## 6 Tests and benchmarks

| Test | What it proves |
| --- | --- |
| `Drives.*` (`dc_fs`) | The mount table parser, the path compare, the list compare, and a watcher that gives an insertion and a removal and keeps its list when a read fails |
| `Removable.*` (`dc_assets`, all back ends) | A drive removed and connected again at a new root: offline, then online at the new root, and the replica stays present. Storages in a folder, unknown storages, guest drives and disabled mounts |
| `TrackMatch.*` (`dc_library`) | The title parser, remixes as different versions, other edits, ISRC forms, the hash compare, and matches across two libraries |
| `Fingerprints.*`, `FingerprintStore.*` (`dc_library`) | The alignment and coverage of two fingerprints, the store and search of fingerprints on each back end, and a sound match that wins over wrong tags |
| `Fingerprint.*` (`dc_analysis`) | The same audio gives the same fingerprint, and a WAV and an MP3 of the same song agree |
| `GuestDrive.*` (`dc_library`) | The catalog, its limits, copies after the drive goes back, a drive removed before the copy, and an import to the library |
| `FileReader.InMemoryPlaysAfterFileIsRemoved` (`dc_audio`) | A track loaded on a deck plays and seeks after its file is removed |
| `DecoderMemory.*` (`dc_media`) | Decode from memory gives the samples of the file, also after the file is removed |
| `FileBytes.*` (`dc_base`) | Whole reads, the size limit, a missing file and the cancel flag |

| Benchmark | Library | Path |
| --- | --- | --- |
| `BM_ParseMountinfo`, `BM_DiffDrives` | `dc_fs` | Each read of the watcher |
| `BM_DetachAttachDrive` | `dc_assets` | Each drive event, in a store with 10,000 files |
| `BM_CatalogGuestDrive` | `dc_library` | The catalog of 200 songs, with and without tags |
| `BM_ParseTitle`, `BM_MatchGuestSong` | `dc_library` | The match of one guest song in two libraries of 10,000 tracks |
| `BM_CompareFingerprints`, `BM_FingerprintCandidates` | `dc_library` | The sound compare of one candidate, and the key search in 1,000 and 10,000 fingerprints |
| `BM_FingerprintAudio` | `dc_analysis` | The fingerprint of 10 s of audio |
| `BM_ReadFileBytes` | `dc_base` | A deck load into memory (10 MiB and 50 MiB) |
| `BM_DecodeFile`, `BM_DecodeMemory` | `dc_media` | Decode from memory must not be slower than decode from a file |
