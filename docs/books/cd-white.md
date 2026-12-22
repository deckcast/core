# White: Video CD and Super Video CD

This document describes Video CD 2.0 (VCD) and Super Video CD 1.0 (SVCD): the tracks, the files, the MPEG streams and the play control.

DeckCast wrote this document. It is not the White Book. The sources are in section 11. The sectors are CD-ROM XA sectors: see [cd-yellow.md](cd-yellow.md).

## 1 Conventions

- "h" shows a hexadecimal number. Bit 0 is the least significant bit.
- Numbers of more than one byte have the most significant byte first.
- A time or a disc address is three BCD bytes: minutes, seconds, frames.
- Positions in a file start at 0.

## 2 The disc

### 2.1 Tracks

![The tracks of a Video CD](images/video-cd-tracks.svg)

| Track | Contents |
| --- | --- |
| 1 | The ISO 9660 file system, the control files, the segment items and the CD-i program |
| 2 and more | One MPEG stream in each track |
| Last tracks | Audio tracks (optional) |

- All data tracks are mode 2. The TOC has the disc type 20h (CD-ROM XA).
- A disc has a maximum of 98 MPEG tracks.
- An MPEG track has a pause of 150 sectors, then empty sectors, then the stream, and then empty sectors.

| Part of an MPEG track | Minimum | Recommended |
| --- | --- | --- |
| Pause | 150 sectors | 150 sectors |
| Front margin | 15 sectors | 30 sectors |
| Rear margin | 15 sectors | 45 sectors |

### 2.2 Fixed addresses

| Address | VCD | SVCD |
| --- | --- | --- |
| 00:02:16 | Primary volume descriptor | The same |
| 00:03:00 | Karaoke information, `KARINFO.BIH` (optional) | Not used |
| 00:04:00 | `INFO.VCD`, 1 sector | `INFO.SVD`, 1 sector |
| 00:04:01 | `ENTRIES.VCD`, 1 sector | `ENTRIES.SVD`, 1 sector |
| 00:04:02 | `LOT.VCD`, 32 sectors | `LOT.SVD`, 32 sectors |
| 00:04:34 | `PSD.VCD`, 256 sectors maximum | `PSD.SVD`, 256 sectors maximum |

`LOT` and `PSD` are necessary only for play control.

### 2.3 Directories

| VCD | SVCD | Contents |
| --- | --- | --- |
| `VCD` | `SVCD` | The control files |
| `MPEGAV` | `MPEG2` | One entry for each MPEG track: `AVSEQnn.DAT` or `MUSICnn.DAT` on VCD, `AVSEQnn.MPG` on SVCD. nn = the track number minus 1 |
| `SEGMENT` | `SEGMENT` | Segment items: `ITEMnnnn.DAT` on VCD, `ITEMnnnn.MPG` on SVCD |
| `EXT` | `EXT` | Extension files, for example `SCANDATA.DAT` and `CAPTnn.DAT` |
| `CDI` | | The CD-i program that plays the disc |
| `KARAOKE` | | Karaoke text |
| `CDDA` | | Entries for the audio tracks |

An SVCD also has `SEARCH.DAT` (Super Video CD) and `TRACKS.SVD` in `SVCD`. See section 6.

### 2.4 Segment items

A segment item is a short motion picture, a still picture or an audio clip in track 1. The items are in segments of 150 sectors. There are a maximum of 1980 segments. An item uses one or more successive segments, and empty sectors fill the last segment.

## 3 INFO file

The file has 2048 bytes. VCD and SVCD use the same structure.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | Identifier: `VIDEO_CD` for VCD, `SUPERVCD` or `HQ-VCD  ` for SVCD |
| 8 | 1 | Version: 2 for VCD 2.0, 1 for SVCD 1.0 |
| 9 | 1 | VCD: 0. SVCD: the system profile, 0 for `SUPERVCD` and 1 for `HQ-VCD` |
| 10 | 16 | Album name |
| 26 | 2 | The number of discs in the album |
| 28 | 2 | The number of this disc |
| 30 | 13 | One bit for each MPEG track. 1 = PAL. The least significant bit of the first byte is track 2 |
| 43 | 1 | Status flags (below) |
| 44 | 4 | The length of the PSD file in bytes |
| 48 | 3 | The address of the first segment item |
| 51 | 1 | Offset multiplier: 8 |
| 52 | 2 | The highest list ID |
| 54 | 2 | The highest segment number |
| 56 | 1980 | Contents of each segment, 1 byte (below) |
| 2036 | 10 | SVCD: the start time of the first 5 discs of the album, 2 bytes each, in seconds. VCD: reserved |
| 2046 | 2 | Reserved |

| Status bit | Meaning of 1 |
| --- | --- |
| 0 | VCD: `KARINFO.BIH` is on the disc |
| 1 and 2 | Viewing restriction, 0 to 3 |
| 3 | The first lines of the picture have special information |
| 4 | The user data of the pictures has closed captions |
| 5 | The next disc starts at list ID 2, not at list ID 1 |
| 6 | The next disc starts at track 3, not at track 2 |
| 7 | VCD: `PSD_X.VCD` and `LOT_X.VCD` are on the disc |

| Bits of a segment byte | Value | VCD | SVCD |
| --- | --- | --- | --- |
| 0 and 1, audio | 0 | None | None |
| | 1 | One channel | One stream |
| | 2 | Stereo | Two streams |
| | 3 | Dual channel | One multichannel stream |
| 2 to 4, video | 0 | None | None |
| | 1 | NTSC still picture | NTSC still picture |
| | 2 | NTSC still picture, normal and high resolution | Reserved |
| | 3 | NTSC motion | NTSC motion |
| | 5 | PAL still picture | PAL still picture |
| | 6 | PAL still picture, normal and high resolution | Reserved |
| | 7 | PAL motion | PAL motion |
| 5 | 1 | The segment is a continuation of the item | The same |
| 6 and 7, overlay | 0 to 3 | 0 | 0 = none, 1 = stream 0, 2 = streams 0 and 1, 3 = all streams |

The SVCD specification writes the least significant bit first in this table. The values above are normal numbers.

## 4 ENTRIES file

The file has 2048 bytes. An entry is a start point in an MPEG track.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `ENTRYVCD` |
| 8 | 1 | Version: 2 for VCD, 1 for SVCD |
| 9 | 1 | 0, or the system profile |
| 10 | 2 | The number of entries, 1 to 500 |
| 12 | 4 × *n* | The track number (BCD) and the address of each entry |

- Each MPEG track has a minimum of one entry at the start of its stream. A track can have 98 more entries.
- An entry points to an access point: a sector that starts with a sequence header and an I-picture.

## 5 Play control

### 5.1 LOT file

The list ID offset table (LOT) has 32 sectors. Bytes 0 and 1 are reserved. A 2-byte offset follows for each list ID, from 1 to 32 767. FFFFh = no list. The first list has the offset 0.

### 5.2 PSD file

The play sequence descriptor (PSD) holds *lists*. An offset in a list is a number of 8-byte units from the start of the file. A list does not cross the end of a sector.

| First byte | List |
| --- | --- |
| 10h | Play list |
| 18h | Selection list |
| 1Ah | Extended selection list: it also has selection areas (only in `PSD_X.VCD`) |
| 1Fh | End list |
| 20h | Command list (SVCD) |

The player starts with list ID 1.

### 5.3 Play list

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | 10h |
| 1 | 1 | The number of items, 1 to 255 |
| 2 | 2 | List ID. Bit 15 = 1: a user cannot start this list directly |
| 4 | 2 | The offset for "previous" |
| 6 | 2 | The offset for "next" |
| 8 | 2 | The offset for "return" |
| 10 | 2 | The play time of each item in 1/15 s. 0 = the full item |
| 12 | 1 | The wait time after each item |
| 13 | 1 | The wait time at an automatic pause (trigger bit of a sector) |
| 14 | 2 × *n* | The play item numbers |

The offset FFFFh disables a function.

| Play item number | Item |
| --- | --- |
| 0, 1 | Nothing |
| 2 to 99 | The full track |
| 100 to 599 | From entry (number − 99) to the end of its track |
| 1000 to 2979 | Segment item (number − 999) |

| Wait time value | Time |
| --- | --- |
| 0 | None |
| 1 to 60 | 1 s to 60 s |
| 61 to 254 | (*n* − 60) × 10 s + 60 s |
| 255 | No limit |

### 5.4 Selection list

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | 18h, or 1Ah for the extended list |
| 1 | 1 | Flags. SVCD: bit 0 = selection areas follow, bit 1 = a command list follows |
| 2 | 1 | The number of selections, 0 to 99 |
| 3 | 1 | The number of the first selection, 1 to 99 |
| 4 | 2 | List ID |
| 6 | 2 | The offset for "previous" |
| 8 | 2 | The offset for "next" |
| 10 | 2 | The offset for "return" |
| 12 | 2 | The offset for "default" |
| 14 | 2 | The offset for a time-out |
| 16 | 1 | The wait time before the time-out |
| 17 | 1 | Bits 0 to 6: the number of times to play the item, 0 = no limit. Bit 7: finish the item before the jump |
| 18 | 2 | The play item number |
| 20 | 2 × *n* | The offset for each selection |

- If the "default" offset is FFFEh or FFFDh, the selections are not for number keys. They give a different "default" list for each entry of the track. With FFFDh, the number keys are disabled.
- If the time-out offset is FFFFh, the player selects one of the selections at random.
- Selection areas have 4 bytes each: left, top, right, bottom. The full picture is 0 to 255 in each direction. The first four areas are for previous, next, return and default.

### 5.5 End list

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | 1Fh |
| 1 | 1 | SVCD: the number of the next disc, or 0 |
| 2 | 2 | SVCD: a still picture to show during the disc change, or 0 |
| 4 | 4 | 0 |

### 5.6 Command list (SVCD)

A command list comes immediately after a list. A player with a command interpreter runs it before that list. Other players ignore it.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | 20h |
| 1 | 2 | The number of commands, 1 to 408 |
| 3 | 2 | List ID |
| 5 | 5 × *n* | The commands: one opcode byte and four operand bytes |

- Commands use an array of 256 variables of 16 bits. Variables 0 to 15 are for general use. Variables from 208 control the player: overlay stream, audio stream, play item, timer, random numbers and next list.
- There are commands to calculate, copy, jump, call and loop. Bits 4 and 3 of the opcode can make a command conditional.

## 6 More SVCD files

| File | Start | Contents |
| --- | --- | --- |
| `SEARCH.DAT` | `SEARCHSV`, 01h, 00h | The number of points (2 bytes), the interval (01h = 0.5 s), then a 3-byte address for each point |
| `TRACKS.SVD` | `TRACKSVD`, 01h, 00h | The number of tracks, then the play time of each track (3 bytes), then the contents of each track (1 byte) |
| `SCANDATA.DAT` | `SCAN_VCD` | The access points of all tracks, for a fast search |
| `CAPTnn.DAT` | `CAPTION_` | Closed captions of a track |

`SEARCH.DAT` is mandatory for the profile `SUPERVCD`. `SCANDATA.DAT` is mandatory for the profile `HQ-VCD`.

## 7 Sectors and packs

| Stream | Channel number | Coding byte |
| --- | --- | --- |
| VCD motion video | 1 | 0Fh |
| VCD still picture | 2 or 3 | 1Fh or 3Fh |
| VCD audio | 1 | 7Fh |
| Empty sector | 0 | 1Fh or 0 |

- Each form 2 sector holds one MPEG pack of 2324 bytes.
- VCD puts video and audio in different sectors. A video packet has a maximum of 2296 bytes. An audio packet has a maximum of 2279 bytes, and 20 zero bytes follow the pack.
- The system clock reference (SCR) increases by 1200 for each sector in the 90 kHz clock.
- The multiplex rate of VCD is 3528 (units of 50 bytes/s).
- SVCD puts one or more packets in each pack. The multiplex rate is a maximum of 6972.

## 8 VCD streams

| Property | NTSC | Film | PAL |
| --- | --- | --- | --- |
| Motion picture size | 352 × 240 | 352 × 240 | 352 × 288 |
| Pictures in each second | 29.97 | 23.976 | 25 |
| Still picture, normal | 352 × 240 | | 352 × 288 |
| Still picture, high resolution | 704 × 480 | | 704 × 576 |

- Video is MPEG-1 with a maximum of 1 151 929 bit/s. The decoder buffer is 46 KB.
- Audio is MPEG-1 layer II, 44.1 kHz, 224 kbit/s, stereo or dual channel. The decoder buffer is 4 KB.
- A normal still picture has a maximum of 46 KB. A high-resolution still picture has a maximum of 224 KB.
- Video uses stream E0h, and audio uses stream C0h. Normal still pictures use E1h. High-resolution still pictures use E2h.

## 9 SVCD streams

| Property | NTSC | PAL |
| --- | --- | --- |
| Motion picture size | 480 × 480 | 480 × 576 |
| Pictures in each second | 29.97 | 25 |
| Still picture | 480 × 480 or 704 × 480 | 480 × 576 or 704 × 576 |
| Longest group of pictures | 36 fields | 30 fields |

- Video is MPEG-2, main profile at main level. A variable bit rate is permitted. The aspect ratio is 4:3 or 16:9. There are a maximum of 2 successive B-pictures.
- The rate of the full stream has a maximum of 2324 × 150 bytes/s, at 2× disc speed.
- Audio is MPEG layer II, 44.1 kHz, with CRC. The bit rate is 32 to 192 kbit/s for mono and 64 to 384 kbit/s for the other modes.
- There are a maximum of two audio streams (C0h and C1h). An MPEG-2 multichannel stream uses C0h and the extension stream C2h.
- Motion video uses stream E0h. Still pictures use stream E1h.
- Each track has video. The stream ends with the program end code.

### 9.1 Overlay graphics

Overlay graphics and text (OGT) are subtitles. They are in private stream 1 (BDh), with the identifier 70h and a stream number of 0 to 3.

| Property | Value |
| --- | --- |
| Display area | 704 × 480 or 704 × 576 |
| Colours | 4: each has Y, Cb, Cr and a mix value of 0 to 255 |
| Highlight areas | Two rectangles with their own colours |
| Maximum size of a page | 135 168 pixels |
| Minimum time between two pages | 1 s |

- The page has the lines of the top field first, and then the lines of the bottom field.
- A pixel is a 2-bit colour. After colour 0, two more bits give the number of extra pixels of colour 0 (0 to 3).
- Each line starts at a byte boundary.
- A page can replace the previous page, or it can move in from one side.

## 10 User data in the pictures

The user data after a picture header has groups: a tag byte, a length byte (tag and length included) and the data.

| Tag | Contents |
| --- | --- |
| 10h | Scan information, 14 bytes: the previous I-picture, the next I-picture, a point 5 s to 10 s before, and a point 5 s to 10 s after |
| 11h | Closed captions (EIA-608), an even number of bytes |

A point is an offset in sectors from the start of the track, as three BCD bytes. Bit 7 of the seconds and frames bytes is 1. FFh FFh FFh = no point.

Scan information is mandatory in each I-picture of an SVCD.

## 11 Sources

- [Video CD 2.0](https://archive.org/details/video-cd-specification-version-2.0-white-book), Philips, Sony, Matsushita and JVC.
- [Super Video CD 1.0](https://archive.org/details/super-video-compact-disc-svcd-system-specification-version-1.0-may-1999), Philips, May 1999.
- [CD-i Bridge 1.0](https://archive.org/details/cd-i-bridge-specification): the rules for discs that also play on a CD-i player.
