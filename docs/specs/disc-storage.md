# Disc storage, file systems and forensics

This document is a plan. It gives the parts of core that DeckCast Dub needs for data discs, disc images and file system forensics, and that other DeckCast programs can also use. The first part is in core: `dc_fs` with the block sources and the ISO 9660 and Joliet reader (see [modules/fs.md](../modules/fs.md)). The other parts are not in core at this time.

The behaviour comes from the clean-room studies in the `deckcast/dub-re-*` repositories. Each study has a `MECHANICS.md` file with the rules and their sources. Use these files as the specification. Do not copy code from them.

## 1 Who uses what

| Part | Dub | Other programs |
| --- | --- | --- |
| File system readers (section 3) | Image browser, Copy, Burn | Keep: open archive discs and disk images. Label: import from a disc or an image |
| File system builders (section 4) | Data discs, DVD-Video and Blu-ray folders burned as they are | Keep: archive discs. Roll: video discs |
| Image containers (section 5) | Read, convert and write images | Keep: store and verify archive images |
| Forensics (section 6) | Recover files and sessions | Keep: recover damaged archives |
| Folder detection (section 7) | Create from a folder | Label and Keep: import a folder |
| Removable drives (section 8) | Burn to USB drives, floppy and card images | Keep: backups to USB drives |
| Window parts (section 9) | The Dub window | Floor, Air, Keep, Label |

## 2 New library: `dc_fs`

`dc_fs` is a new library at layer 3, next to `dc_cd`. It uses `dc_base` and no other library. It reads and writes file systems and image files. It does not send commands to drives: `dc_cd` does that, and gives sectors to `dc_fs` through the `BlockSource` interface.

| Header | Contents |
| --- | --- |
| `deckcast/fs/block_source.hpp` | `BlockSource`: read blocks by number, block size, block count, and the map of unreadable blocks. Adapters for a file, a memory buffer, a range of another source, and a `dc_cd` drive |
| `deckcast/fs/volume.hpp` | `Volume`, `Entry`, `EntryKind` (file, folder, link, deleted, lost), `Extent`, and `open_volume`, which finds the file system |
| `deckcast/fs/partition.hpp` | MBR (with extended partitions), GPT, Apple Partition Map and the session table of a multisession CD |
| `deckcast/fs/build.hpp` | The ISO 9660, Joliet and UDF builders (section 4) |
| `deckcast/fs/image.hpp` | The image containers (section 5) |
| `deckcast/fs/recover.hpp` | The forensic scans (section 6) |
| `deckcast/fs/detect.hpp` | Folder detection (section 7) |
| `deckcast/fs/hash.hpp` | MD5, SHA-1 and SHA-256 of a source, and checksum files with the lines `hex *name` |

All functions are for worker threads. Do not use them on the audio thread. Each long operation takes a progress function and a cancel flag.

## 3 File system readers

Read these file systems. Each reader gives the folders, the files, the sizes, the times and the extents of each file.

- Discs: ISO 9660 (levels 1 to 3, more than one extent for each file), Joliet, Rock Ridge, UDF 1.02 to 2.60 (with the metadata partition), HFS and HFS+ on hybrid discs, CD-i, XDVDFS.
- Disks and cards: FAT12, FAT16, FAT32, exFAT, NTFS, HFS+, HFSX, APFS, ext2, ext3, ext4, XFS, UFS1, UFS2, Btrfs, ReFS.
- DVD-Video and DVD-Audio: the titles and the chapters from the IFO files, next to the files.

Do the readers in this order: ISO 9660 and Joliet, UDF, FAT, exFAT, NTFS, HFS+, ext, then the others. Each reader gets fuzz tests with damaged volumes: a reader must not crash or loop on bad data.

## 4 File system builders

- ISO 9660 and Joliet: name levels, file dates, volume labels and identifiers, files of 4 GiB and more in more than one extent of 0xFFFFF800 bytes.
- UDF 1.02, 1.50, 2.00, 2.01, 2.50 and 2.60. DVD-Video discs use UDF 1.02 with ISO 9660, and put `VIDEO_TS` first.
- El Torito boot catalogs with BIOS and UEFI entries, and the boot information table.
- Multisession: carry over the files of the last session by reference.

The builders write to a `BlockSink`, so that one builder writes an ISO file, a disc through `dc_cd`, or a USB drive.

## 5 Image containers

Read and write ISO, BIN and CUE (more than one file, track and session), CloneCD (CCD, IMG and SUB) and Alcohol (MDS and MDF). Read Nero (NRG), DiscJuggler (CDI), BlindWrite (B5T and B6T), GDI, PDI, GI, C2D and ISZ. Read and write the disk images VHD (fixed, dynamic and differencing), VHDX, VMDK, VDI, QCOW2, CSO, ZSO and DAX. Read the forensic images E01, Ex01, L01 and Lx01.

Each container gives a `BlockSource` for each track or each partition, and the sub-channel when the image has it.

## 6 Forensics

Forensics is read only. It never writes to the source. Each recovered item has a kind (deleted, lost, earlier session), a confidence, and the extents that it was read from, so that a program can show where the data came from.

### 6.1 Deleted files

- FAT, exFAT and FATX: deleted folder entries. For a fragmented file, use the start cluster, then the next free clusters until the size is complete.
- NTFS: deleted MFT records, and the names from the slack of the `$I30` folder indexes.
- ext3 and ext4: the block map from the newest journal copy of the inode while it was alive.
- HFS and HFS+: catalog records in unlinked leaf nodes and in the free space of nodes.
- APFS: deleted files in free copy-on-write file system tree nodes. Stop after 262 144 free blocks.
- ReFS: deleted folder rows from the node slack.

Keep a deleted file only when some of its data is meaningful: not all zero, not one repeated byte, not fully written over by live files, or with a header that agrees with its extension.

### 6.2 Hidden and overwritten sessions

A multisession disc can hide earlier sessions: the newest session gives the file system that a computer shows, and the files of the earlier sessions stay on the disc.

- Read the TOC of each session, and open the file system of each session (ISO 9660 volume descriptors at the start of the session, and UDF anchors at the start of the session plus 256).
- Show each session as its own volume. Mark the files that a later session deleted or replaced.
- When the TOC is damaged, search the disc for volume descriptors and UDF anchors to find the sessions again.
- When the size of a session is not known, use a gap of 11 400 sectors between sessions (lead-out 6750, lead-in 4500, pregap 150).
- On a rewritable disc, a new format can write over the start of an old session. Read past the new data and search for the old volume descriptors and file entries.

### 6.3 Lost files

Search free space for files by their headers (JPEG, PNG, PDF, ZIP, Office files, WAV, FLAC, MP3, MP4 and others). Align the search to 512 bytes on disks and 2048 bytes on discs. On a volume with a known file system, search only the free clusters from the allocation map. For JPEG files, join the parts across live clusters: try up to 512 clusters and 64 decodes.

### 6.4 Unreadable sectors

Retry each bad sector (0, 1, 3, 5, 10 or 20 times; 3 is the default). Fill the sectors that stay unreadable with zeros, count them in the log, and mark the files that contain them.

## 7 Folder detection

`detect_folder` examines a folder and gives what it holds, so that a program can offer the correct task:

| The folder has | Result |
| --- | --- |
| `VIDEO_TS` with IFO and VOB files | DVD-Video. Also check that the IFO tables and the VOB sizes agree |
| `AUDIO_TS` with AOB files | DVD-Audio |
| `BDMV` and `CERTIFICATE` | Blu-ray |
| Audio files only | Audio, with the total length and the track order (from the tags, then from the file names) |
| A CUE sheet with its files | CD image |
| Video files | Video |
| Other files | Data, with the total size |

## 8 Removable drives

List the USB drives, the memory cards and the floppy drives, and tell when one is connected or removed. Give the size, the bus, the model and the partitions of each drive. Write an image to a drive only when the drive is removable and is not the system drive, and only after the user agrees. On Windows, lock and dismount the volumes first.

## 9 Window parts in `dc_ui`

- **Tab bar.** Tabs with sub-tabs, keyboard navigation and screen reader roles. Dub has a temporary version made of toggle buttons in `app/shell.cpp`.
- **Side rail.** A narrow column of panels, such as Devices and Jobs.
- **Shortcuts in the root.** At this time, a `MenuItem` shortcut is only a label, and a key gets to the program only when a widget has the focus. A shortcut table in `Root` must call the menu commands from all places in the window.
- **Job queue.** A model of background jobs with a name, a state, progress and Cancel, and a panel that shows it.
- **Dub product.** `Product::dub` and `Mark::dub` with the three ember flames (`#FF7A45`) in place of `Product::ripper`.
- **Card height.** A `Card` that holds a label with wrapped text measures a height that is too small, so its body goes past the bottom edge. Fix the measure.

## 10 Order of work

1. `BlockSource`, the ISO 9660, Joliet and UDF readers, and the CUE, CloneCD and ISO containers.
2. The ISO 9660, Joliet and UDF builders with El Torito, and folder detection.
3. Hidden and overwritten sessions (section 6.2), because Dub needs them to copy multisession discs.
4. FAT, exFAT and NTFS readers with deleted files (section 6.1), and the lost-file search (section 6.3).
5. The other file systems and containers.
6. The window parts of section 9, as the programs need them.

Each step comes with tests, and with Google Benchmark benchmarks for the scans and the builders (the bulk-data paths).
