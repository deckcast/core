# dc_fs

`dc_fs` is layer 3 of core. It reads and writes the file systems of discs, disks and image files. It uses `dc_base`, and `dc_formats` for the DSD audio of SACD images. The plan for the full library is in [specs/disc-storage.md](../specs/disc-storage.md). The CD-i plan is in [specs/cdi.md](../specs/cdi.md).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fs/block_source.hpp` | `BlockSource` (`block_size`, `block_count`, `read`, `read_bytes`), `MemorySource`, `FileSource` and `RangeSource` |
| `deckcast/fs/block_sink.hpp` | `BlockSink` (`block_size`, `write`), `MemorySink` and `FileSink` |
| `deckcast/fs/volume_header.hpp` | `VolumeHeader`, `default_header`, `updated_header`, `header_of` and `now_local` |
| `deckcast/fs/iso_builder.hpp` | `IsoBuilder` (`add_folder`, `add_file`, `build`, `iso_name`), `IsoBuildOptions`, `IsoBuildResult`, `FileReader`, `file_reader` and `bytes_reader` |
| `deckcast/fs/sacd.hpp` | `SacdDisc`, `SacdArea`, `SacdTrack`, `SacdFrame`, `read_sacd`, `read_sacd_frames`, `read_sacd_track` and `sacd_text_to_utf8` |
| `deckcast/fs/iso9660.hpp` | `DateTime`, `Extent`, `Entry`, `VolumeInfo`, `ReadLimits`, `IsoOptions`, `IsoVolume` (`info`, `root`, `list`, `find`, `read`, `walk`, `damaged`), `open_iso9660`, `has_iso9660`, `parse_record_date`, `parse_volume_date` and `joliet_to_utf8` |
| `deckcast/fs/cdi.hpp` | `CdiSubheader`, `cdi_edc`, `cdi_encode_sector`, `cdi_fill_ecc`, `cdi_check_sector`, `CdiLabel`, `CdiEntry`, `CdiSector`, `CdiVolume` (`label`, `folders`, `list`, `find`, `walk`, `read_sectors`, `read`, `damaged`), `has_cdi`, `open_cdi`, `CdiBuilder` (`add_folder`, `add_file`, `add_realtime_file`, `build`, `valid_name`), `CdiRealtimeFile`, `CdiBuildOptions` and `CdiBuildResult` |
| `deckcast/fs/cdi_plan.hpp` | `plan_cdi_record`, `CdiAudioStream`, `CdiPayload`, `CdiPlanOptions`, `CdiRecordPlan` and `CdiLatePayload` |

## Block sources

A file system reader reads all data through a `BlockSource`. A source has a block size and a number of blocks, and is read only.

| Source | Use |
| --- | --- |
| `MemorySource` | Bytes in memory. The tests and small images |
| `FileSource` | An image file, such as an ISO file. `FileSource::open(path, 2048)` |
| `RangeSource` | A range of another source: one session of a disc, one partition of a disk, or one track of an image |

One source must be used by one thread at a time.

## ISO 9660 and Joliet

`open_iso9660(source, options)` reads the volume descriptors from block 16 of the session, to the terminator. It uses the Joliet names when the volume has a Joliet descriptor (levels 1, 2 and 3) and `prefer_joliet` is true. Set `session_start` to open an earlier session of a multisession disc: the descriptors are then 16 blocks after it. The extents of files are absolute block numbers on the source.

- `list` gives the entries of a folder without "." and "..". It removes the ";1" version from the names. A file of 4 GiB or more has a record for each extent; `list` gives one entry with all extents.
- `find` finds an entry from a path such as `/PHOTOS/IMG_0412.JPG`.
- `read` reads a file from a byte offset, across its extents.
- `walk` visits all entries.

The reader is safe on damaged images. A bad record ends the folder, and `damaged()` is then true. `walk` does not open a folder two times, so a loop in a damaged image ends. `ReadLimits` sets the deepest folder (64), the largest number of entries in one folder (1,000,000) and the largest folder (64 MiB). The fuzz test changes random bytes of a valid image 3000 times.

The reader does not read Rock Ridge, UDF or El Torito at this time. They come in the next steps of the plan.

## Volume headers

`VolumeHeader` holds each identifier and each date of a volume: label, system, volume set, publisher, data preparer, application, the copyright, abstract and bibliographic files, and the creation, modification, expiration and effective dates. A program can set each field.

`dc_fs` does not know the name of the program. The program gives the defaults:

- `default_header("DeckCast Dub 0.2.0", label, now_local())` for a new volume. The preparer and the application are the program. The creation, modification and effective dates are now. The volume does not expire.
- `updated_header(header_of(volume.info()), now_local())` for a change to an existing volume. All fields stay, and the modification date becomes now.

`now_local()` gives the local date and time with the offset from UTC.

## ISO 9660 and Joliet builder

`IsoBuilder` collects files and folders, then `build(sink, options)` writes one volume to a `BlockSink`.

- `add_file(path, size, date, reader)` adds a file. The reader gives the data in order. `file_reader(path)` reads a file on disk, and `bytes_reader(bytes)` reads bytes in memory. `add_folder(path, date)` adds a folder. The parent folders are added when they are not there.
- The builder keeps the date and the time zone of each file and folder. An entry without a date gets no date: the builder does not use the clock.
- `options.header` gives the volume header. ISO 9660 writes the identifiers in upper case, and Joliet keeps them as they are.
- `options.level` is the ISO 9660 level: 1 (8.3 names), 2 (31 characters) or 3. At level 3, a file larger than 0xFFFFF800 bytes gets more than one extent. Levels 1 and 2 refuse such a file.
- `options.joliet` adds a Joliet tree with the full Unicode names, up to 64 characters. Two names that become the same get "~1", "~2" and so on.
- `options.session_start` is the first block of a session on a multisession disc. Block 0 of the sink is that block, and the extents are absolute.

The reader gives back each field that the builder writes. The tests build volumes and read them with `open_iso9660`.

## SACD images

`read_sacd(source)` reads an SACD disc image (Scarlet Book) without encryption. The image can have 2048, 2054 or 2064 bytes in each stored sector. The reader finds the size from the place of the master TOC.

- `SacdDisc` holds the master TOC: the version, the album set, the catalogue numbers, the genres, the date, the language and the album and disc text. It also holds the stereo area and the multi-channel area, when the disc has them.
- `SacdArea` holds the area TOC: the frame format (plain DSD 3 in 14, 3 in 16, or DST), the channels, the play time, the audio sectors, the area text and the tracks.
- `SacdTrack` holds the start and the length in frames (1/75 s), the start sector, the ISRC, the genre and the track text.
- `read_sacd_frames(source, disc, area, first, count)` gives the audio frames from frame `first`. It selects the frames by the time codes in the audio sectors. The start sector of a track is only a seek hint.
- `read_sacd_track(source, disc, area, track)` gives a track as `formats::DsdAudio`, which `formats::write_dsf` and `formats::write_dsdiff` can write. A DST-coded frame gives `ErrorCode::unsupported`, because core has no DST decoder yet. A missing frame becomes DSD silence.
- Text in the Latin character sets becomes UTF-8. Other character sets are given back without a change.

The reader is written from a clean-room description of the format, not from the code of other readers. The tests build images with `tests/sacd_image.hpp`. The reader also gives the same bytes as an independent test image of the clean-room work (the SHA-256 of each channel).

## Benchmarks

`dc_fs_bench` has these benchmarks:

- `BM_IsoWalk`: open a volume with 1600 files in 40 folders and walk it.
- `BM_IsoRead`: read a file of 8 MiB in parts of 64 KiB.
- `BM_IsoBuildManyFiles`: build a volume with 1600 small files in 40 folders.
- `BM_IsoBuildData`: build a volume with one file of 8 MiB.
- `BM_SacdReadTrack`: read a stereo SACD track of 10 seconds as DSD.

## CD-i

CD-i discs (Green Book) use raw 2352-byte Mode 2 sectors. Use a `FileSource` or `MemorySource` with a block size of 2352 for a BIN file; block 0 of the source is 00:02:00.

- **Sectors.** `cdi_encode_sector` writes a complete raw sector: sync, header, the two subheader copies, the data, the EDC, and for Form 1 the P and Q parity. `cdi_check_sector` finds a bad sync, a wrong address, different subheader copies, a bad EDC or a bad ECC. A Form 2 sector with an EDC of zero is good.
- **Reader.** `open_cdi` reads the disc label from block 16 to the terminator, then the path table. `list`, `find` and `walk` read the folders. `read_sectors` gives the sectors of a file with their subheaders: from the first block, the sectors with the file number of the entry, to the EOF sector. `read` gives the Form 1 data of a file. The reader accepts a root whose second record is named 0x00 or 0x01, and does not depend on the order of the records. `CdiReadLimits` and a set of visited folders protect it from damaged images.
- **Builder.** `CdiBuilder` writes one CD-i track from block 0: 16 message sectors, the label (one volume descriptor and the terminator), 2250 message sectors, the path table, the folders in path table order, then the files. `add_file` adds Form 1 data; `add_realtime_file` adds sectors in the order the author gives (audio, video, data and empty sectors), with a file number from 1 to 255. The builder sets EOR and EOF on the last sector of each file. `min_track_blocks` pads the track with empty Form 2 sectors (4 s by default), and `tail_message_blocks` adds the 2250 message sectors that come before CD-DA tracks.

The tests check the sector bytes against the reference script of the clean-room description, whose EDC and ECC agree with every sector of a real 1995 CD-i disc. The C++ reader also read that disc (223 952 sectors, 76 folders, 1412 entries) with no bad sector. The benchmarks are `BM_CdiEdc`, `BM_CdiEncodeForm1`, `BM_CdiCheckForm1`, `BM_CdiBuild` and `BM_CdiPlanRecord`.

**Real-time record planner.** `plan_cdi_record` makes the sectors of one real-time record. The player reads 75 sectors each second, and each audio stream needs one sector in every N sectors (N comes from the audio level). The planner puts the audio sectors at `first`, `first + N`, `first + 2N` and so on. Then it fills the free sectors with the video and data payloads, in the order of the input, and with empty Form 2 sectors when no payload is left. The last sector gets EOR, and EOF when `CdiPlanOptions::end_of_file` is set. A payload whose last sector comes at or after its `deadline` goes into `CdiRecordPlan::late`, so that the author can make the picture smaller, use a lower audio level or start the picture earlier. The planner refuses two audio streams that want the same sector.
