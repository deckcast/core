# DVD-VR: video recordings

This document describes the files that a DVD video recorder or a DVD camcorder writes in the *Video Recording* (VR) format. This format is not DVD-Video. Many players for DVD-Video cannot play it.

DeckCast wrote this document. It is not the DVD Video Recording book of the DVD Forum, and we did not read that book. The main source is an open program from the analysis of discs: see section 7. It does not explain all the fields.

## 1 Conventions

- Positions are decimal, from 0. Numbers have the most significant byte first.
- A value with `h` is hexadecimal.
- A sector has 2048 bytes.
- **(?)** marks a field whose meaning is not sure.
- MPEG program streams, packs and VOBUs are the same as in [dvd-video.md](dvd-video.md).

## 2 Structure

| Item | DVD-VR | DVD-Video |
| --- | --- | --- |
| Discs | DVD-RAM, DVD-RW, DVD-R | All |
| File system | UDF 2.00 | UDF 1.02 with ISO 9660 |
| Changes after the recording | The user can delete, divide and join recordings | None |
| Free space | A new recording can use all the free space, also in parts | – |
| Playlists | Yes | Program chains |

All files are in the folder `DVD_RTAV`:

| File | Contents |
| --- | --- |
| `VR_MANGR.IFO` | Manager: the list of the recordings, with their names and times |
| `VR_MANGR.BUP` | Copy of the manager |
| `VR_MOVIE.VRO` | All recordings: one MPEG program stream after the other |

- The file system rules are in [dvd-recordable.md](dvd-recordable.md), section 8.
- The video is MPEG-1 or MPEG-2. The audio is Dolby Digital, MPEG or LPCM.
- The maximum rate is 10.08 Mbit/s, as for DVD-Video.
- The aspect ratio in the manager is the correct one. The video stream itself can have a different value.
- A recording is a *program*. A *program set* is a list of programs with a name. The default program sets show all the recordings. The user can make other sets: these are the playlists.

![From the manager to the recordings](images/dvd-vr-structure.svg)

## 3 Header of the manager

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 12 | `DVD_RTR_VMG0` |
| 12 | 4 | Last byte of the manager |
| 16 | 12 | Reserved |
| 28 | 4 | Last byte of the general information (?) |
| 32 | 2 | Version: `0011h` is version 1.1 |
| 34 | 33 | Not known |
| 67 | 1 | Character set of the names |
| 68 | 30 | Not known |
| 98 | 64 | Name of the disc or of the format |
| 162 | 64 | Name of the disc, of the format or a time |
| 226 | 30 | Reserved |
| 256 | 4 | Position of the program table |
| 260 | 4 | Position of a different table (?) |
| 264 | 12 | Copy protection. Not in this document |
| 276 | 28 | Reserved |
| 304 | 4 | Position of the default program sets |
| 308 | 4 | Position of a different table (?) |
| 312 | 4 | Position of the program sets of the user (?) |
| 316 | 4 | Position of a different table (?) |
| 320 | 32 | Reserved |
| 352 | 4 | Position of more text for the programs, for example the television channel |
| 356 | 4 | Position of a different table (?) |
| 360 | 152 | Reserved |

Positions count from the start of the file.

| Character set | Meaning |
| --- | --- |
| `00h` | ASCII |
| `01h` | ISO 646 |
| `10h` | JIS Roman and JIS Kanji |
| `11h` | ISO 8859-1 |
| `12h` | Shift JIS |

## 4 Program table

| Part | Len | Contents |
| --- | --- | --- |
| Header | 8 | 2 zero bytes, number of tables for VRO files (1), number of stream formats (1), last byte (4) |
| Stream formats | 60 each | Section 4.1 |
| Number of programs | 2 | |
| List | 4 each | Position of each program, from the start of the program table |
| Programs | … | Section 4.2 |

### 4.1 Stream format

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Video format |
| 2 | 1 | Number of audio streams |
| 3 | 1 | Not known |
| 4 | 3 | Format of audio stream 1 |
| 7 | 3 | Format of audio stream 2 |
| 10 | 50 | Not known |

Video format:

| Bits | Contents |
| --- | --- |
| 15–14 | 0 = MPEG-1, 1 = MPEG-2 |
| 13–12 | 0 = NTSC (480 lines), 1 = PAL (576 lines) |
| 11–10 | 0 = 4:3, 1 = 16:9 |
| 5–3 | Pixels in a line: 0 = 720, 1 = 704, 2 = 352, 3 = 352 with half of the lines, 4 = 544 (?), 5 = 480 |
| Other bits | Not known |

Audio format:

| Pos | Bits | Contents |
| --- | --- | --- |
| 0 | 7–5 | 0 = Dolby Digital, 2 = MPEG-1, 3 = MPEG-2 with extension, 4 = LPCM |
| 1 | 3–0 | Number of channels minus 1. 9 = two mono channels, for example for two languages |
| 2 | | Not known. 7 and 9 were seen. Probably the bit rate (?) |

### 4.2 Program

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Attributes. Bit 7: the record has the 12 bytes at position 21 |
| 2 | 5 | Date and time of the recording |
| 7 | 1 | Not known |
| 8 | 1 | Number of the stream format, from 1 |
| 9 | 6 | First time of the video |
| 15 | 6 | Last time of the video |
| 21 | 12 or 0 | Connection to the program before or after (?) |
| … | 2 | Not known |
| … | 10 | Map header |
| … | 7 each | Time entries |
| … | 3 each | VOBU entries |

The date and time has 40 bits. A year of 0 means "not set".

| Bits | Contents |
| --- | --- |
| 39–26 | Year |
| 25–22 | Month |
| 21–17 | Day |
| 16–12 | Hour |
| 11–6 | Minute |
| 5–0 | Second |

A time of the video has the value of the 90 kHz clock (4 bytes) and an extension (2 bytes).

Map header:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Number of time entries |
| 2 | 2 | Number of VOBU entries |
| 4 | 2 | Time offset (?) |
| 6 | 4 | First sector of the recording in `VR_MOVIE.VRO` |

A *VOBU* is a group of pictures of approximately 0.5 seconds. Bits 9–0 of a VOBU entry are the number of its sectors. The meaning of the other 14 bits and of the time entries is not in our sources. The time entries are probably for a fast search.

**To find a VOBU:** start at the first sector of the recording, and add the lengths of all the VOBUs before it.

## 5 Program sets

| Part | Len | Contents |
| --- | --- | --- |
| Header | 4 | Not known (1), number of sets (1), number of programs on the disc (2) |
| Sets | 142 each | See below |

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Not known |
| 2 | 2 | Number of programs in the set |
| 4 | 64 | Name in ASCII |
| 68 | 64 | Name in the character set of the disc |
| 132 | 2 | Number of the set (?) |
| 134 | 2 | First program to play. Some recorders write 0 or `FFFFh` |
| 136 | 6 | Not known |

- A name can fill all the 64 bytes. Thus it does not always have a zero byte at its end.
- The default sets use the programs in sequence: the first set has the first programs, the next set has the subsequent programs. Do not use position 134 to find the programs.

## 6 Notes for a program that reads these discs

- Two recordings can have the same date and time. Do not use it alone as a file name.
- To play a recording that was changed, use the manager. The VRO file can still have the deleted parts.
- A VRO file has no navigation packs of DVD-Video. A program that makes a DVD-Video must add them.

## 7 Sources

- [dvd-vr](https://www.pixelbeat.org/programs/dvd-vr/) by Pádraig Brady: version 0.9.7, licence GPL-2.0 or later. We read its source code to learn the layout in sections 3 to 5. We did not copy its code.
- [DVD-VR](https://en.wikipedia.org/wiki/DVD-VR), Wikipedia: the structure and the maximum rate.
