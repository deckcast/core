# Blue: Enhanced Music CD

This document describes the Enhanced Music CD (also "CD Extra" or "CD Plus"): an audio CD with a data session after the music.

DeckCast wrote this document. It is not the Blue Book of Philips and Sony. The sources are in section 9.

This description is from version 0.9 of the format (May 1995). Compare a disc with a commercial disc before you send it to a replication plant.

## 1 Conventions

- "h" shows a hexadecimal number. Positions start at 0.
- Numbers of more than one byte have the most significant byte first.
- "cc" is a two-letter country code (ISO 3166). "nn" is a track number.

## 2 The disc

![The two sessions of an enhanced CD](images/enhanced-cd-sessions.svg)

| Session | Contents |
| --- | --- |
| 1 | Audio tracks only, 98 maximum. It obeys [cd-red.md](cd-red.md) |
| 2 | One CD-ROM XA data track. It obeys [cd-yellow.md](cd-yellow.md) |

- An audio player plays session 1. It does not go to session 2.
- A computer finds session 2 with the multisession items in the lead-in. See [cd-orange.md](cd-orange.md), section 8.
- The disc is a pressed disc or a CD-R.
- Sector addresses count from the start of the disc:

  ```math
  \mathrm{LSN} = 4500 \times \mathrm{minutes} + 75 \times \mathrm{seconds} + \mathrm{frames} - 150
  ```

## 3 Files

The primary volume descriptor is in sector 16 of session 2.

| Path | Necessary | Contents |
| --- | --- | --- |
| `AUTORUN.INF` | Yes | The program that a computer starts |
| `CDPLUS` | Yes | `INFO.CDP`, `SUB_INFO.cc`, lyrics and MIDI |
| `PICTURES` | Yes | Pictures of the package and of the tracks |
| `DATA` | No | More data |

- All files have version number 1.
- If the disc has a CD-i program, the system identifier of the volume is `CD-RTOS CD-BRIDGE`.

## 4 INFO.CDP

This file has one sector. It is in sector 75 of session 2: one second after the start of the data track.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `CD_PLUS ` (with a space at the end) |
| 8 | 4 | Version: `0090` |
| 12 | 16 | Album identification |
| 28 | 2 | The number of discs in the album |
| 30 | 2 | The number of this disc |
| 32 | 1 | The number of `SUB_INFO` files, 1 to 200 |
| 33 | 15 | 0 |
| 48 | 10 × *n* | One entry for each `SUB_INFO` file |

| Pos in the entry | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Country code |
| 2 | 4 | The address of the file, from the start of session 2 |
| 6 | 4 | The size of the file |

## 5 SUB_INFO files

A `SUB_INFO.cc` file has the text of the album for one country.

| Part | Contents |
| --- | --- |
| 1 | `SUB_INFO` and the version |
| 2 | The character sets, as ISO 2022 escape sequences without the ESC byte. `%S` = Shift-JIS |
| 3 | The number of information packets, 2 bytes |
| 4 | The information packets |

### 5.1 Information packet

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Identifier |
| 1 | 1 | The length of the data. 255 = the next packet continues the data |
| 2 | *n* | The data. A zero byte follows if the length is odd |

- The packets of the album are first. The packets of each track follow, in the order of the tracks. A track identifier packet starts each group.
- The identifiers in a group are in ascending order.
- 0Dh in a text is a new line.

### 5.2 Items

The items are, in the order of their identifiers:

1. Track identifier
2. Album title, UPC and ISBN
3. Track title, notes, principal artist, other artist, composer and original composer
4. Creation date, publishing date, publisher and ISRC
5. References to lyrics, still pictures and a MIDI file
6. Genre (4 codes maximum), tempo and key

The archived copy is a scan of low quality, and we cannot read all the identifier values without doubt. Thus this document does not list them. Get them from the specification or from a commercial disc.

## 6 Lyrics

A `LYRICSnn.cc` file has packets with a length byte, a time and a text line. The time is three bytes (minutes, seconds, frames) from the start of the track.

## 7 Pictures

| File | Contents |
| --- | --- |
| `JACKET01` | The front of the package. This picture is necessary |
| `JACKET02` | The rear of the package |
| Pictures with a track number | A picture for the track. 00 = the disc |

Each picture is there in these formats:

| Format | NTSC | PAL | Coding | Sector form |
| --- | --- | --- | --- | --- |
| Small | 176 × 112 | 176 × 144 | MPEG-1 still | 2 |
| Normal | 352 × 240 | 352 × 288 | MPEG-1 still | 2 |
| Large | 704 × 480 | 704 × 576 | MPEG-1 still | 2 |
| Computer | See the specification | See the specification | JPEG | 1 |

The last letter of the file extension shows the format: S, N, L or J. The MPEG streams obey the still picture rules of [cd-white.md](cd-white.md).

## 8 MIDI

`TRACKnn.MID` is a General MIDI file for track nn.

## 9 Sources

- [Enhanced Music CD specification, version 0.9](https://archive.org/details/sony-philips-compact-disc-digital-audio-enhanced-music-cd-specificiation-version), Philips and Sony, May 1995 (tentative).
- [ECMA-394](https://archive.org/details/ECMA394): the multisession structure.
