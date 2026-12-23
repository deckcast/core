# dc_vcd

`dc_vcd` is layer 3 of core. It makes Video CD 2.0 and Super Video CD 1.0 discs: the disc model with the playback control (the menus), the reader of MPEG program streams, the tables of the disc and the writer of the raw sectors. It uses `dc_base` and `dc_fs`. It does not encode video: `dc_media` does that (see [media.md](media.md)).

The clean-room description is `dub/clean-room/vcd-format.md` in the project files. It comes from public descriptions of the format and from black-box tests of GNU VCDImager. Do not read the source code of other Video CD programs.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/vcd/disc.hpp` | `Disc`, `DiscKind`, `Track`, `Segment`, `ControlList` (`PlayList`, `SelectionList`, `EndList`), `PlayRef`, `Link`, `Area`, `Problem` and `check_disc` |
| `deckcast/vcd/mpeg_stream.hpp` | `PackFile`, `StreamFacts`, `AccessPoint`, `ScanField`, `PackKind` and `check_stream` |
| `deckcast/vcd/still_stream.hpp` | `still_size` and `make_still_stream` |
| `deckcast/vcd/tables.hpp` | The makers and readers of INFO, ENTRIES, LOT and PSD, `make_tracks`, `make_search`, `ItemNumbers` and the wait times |
| `deckcast/vcd/writer.hpp` | `DiscWriter`, `PlanOptions`, `DataFile`, `TrackPlace`, `SegmentPlace` and `scan_positions` |

## Disc model

A `Disc` has MPEG tracks, segment items and lists. A track can have entries (chapters). A segment item is a still, a short clip or a sound that a menu shows. All times are 90 kHz ticks, as in `dc_dvd`.

The lists are the playback control. A `PlayList` plays items one after the other. A `SelectionList` shows an item and waits for a number. An `EndList` stops. Each list has links for the previous, next and return keys. The player starts with the first list. A disc without lists has no playback control: the player then plays its tracks.

The list body is a `std::variant`, not a class hierarchy. The set of three kinds is closed by the disc format, and four modules visit it: the check, the writer, the reader and the player in Dub. This is the same choice as in the scripts of `dc_dvd`.

`check_disc()` gives the problems of the model. An error makes a disc that cannot be made. A warning is a problem that some players can have.

## MPEG streams

`PackFile::open()` reads a program stream once. It does not decode the pictures. It finds:

- the packs. Each pack goes into one sector, so a pack can have at most 2324 bytes. A shorter pack gets zeros.
- the facts of the video and of the sound: the size, the rates, the channels and the playing time.
- the access points. An access point is a pack with a sequence header, a group header and an I-picture. A player can start only there.
- the scan information blocks of a Super Video CD.

It also reads the `.DAT` files that a computer copies from a Video CD. Such a file has a RIFF header and raw sectors.

A header can start in one pack and end in the next pack. The scanner keeps the last bytes of each packet and reads them again with the next packet. The scan for start codes looks at one byte in three.

`check_stream()` compares the facts with the disc format. An empty result means that the file can go on the disc as it is, without a new encode.

## Stills

The usual multiplexers put video into stream E0 only. A still must be in stream E1 (normal resolution) or E2 (high resolution). `make_still_stream()` makes these streams from the elementary streams of `encode_disc_still()`. An item of high resolution also has the picture of normal resolution. The order of the two pictures (normal first) is our choice, and so are the size limits of 40 KiB and 224 KiB. No test on a hardware player confirms them.

## Disc writer

`DiscWriter::plan()` checks the disc, opens the MPEG files and gives each part its place:

| Sectors | Contents |
| --- | --- |
| 16 to 149 | The volume descriptors and the folders (ISO 9660, CD-ROM XA) |
| 150, 151 | INFO and ENTRIES |
| 152, 184 | LOT and PSD, when the disc has lists |
| next | TRACKS.SVD and SEARCH.DAT of a Super Video CD |
| 225 and later | The segment items, 150 sectors for each segment |
| next | The extended playback control of a Video CD, then the other files |
| 300 or later | The end of track 1. Each MPEG track then has 150 empty sectors before it |

`write()` writes all sectors in order to a `BlockSink` with 2352-byte blocks: a BIN file or a CD writer. `cue_sheet()` gives the CUE sheet. Entries are the index points 02 and higher.

An entry goes to the access point that is nearest to its time. The writer fills the scan information of a Super Video CD: the access points before and after the picture, and those 10 seconds before and after it.

`PlanOptions::files` adds files to the data track, for example the CD-i program. `PlanOptions::any_stream` accepts MPEG files that do not agree with the format. The problems are then warnings.

These parts of the format are not made: the karaoke area, `SCANDATA.DAT`, and the auto-pause points.

## Tests and benchmarks

The unit tests make synthetic streams. They check the EDC and the address of each sector, read the volume with `open_iso9660`, read each table back, and give damaged tables and files to the readers.

`tools/vcd_check.py` is the black-box check. `ffmpeg` encodes tracks and a menu for the four kinds of disc, and `dc_vcd_sample` makes the images. `vcd-info` must read the tables and the playback control without a warning. `vcdxrip` must give back the tracks.

`BM_VcdScanStream` reads a stream of about 20 MB, and `BM_VcdWriteDisc` writes the disc of such a stream. In a Release build on a 4-core Linux computer, the scan gives about 2.5 GB/s and the writer about 1.2 GB/s. The CPU time for a full disc is less than 1 second. Most of the time of the writer is the EDC.
