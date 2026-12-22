# DVD-Audio

This document describes a DVD-Audio disc: the files, the audio packs and the navigation tables.

DeckCast wrote this document. It is not the DVD-Audio book of the DVD Forum, and we did not read that book. The sources are an open description from the analysis of discs, a technical guide of Pioneer, a public patent of JVC and the manual of an authoring program: see section 10. They do not explain all the fields.

Open source programs explain more fields. Those facts are in a different document, [dvd-audio-programs.md](dvd-audio-programs.md), so that this document has only facts from written descriptions.

## 1 Conventions

- Positions are decimal, from 0. Numbers have the most significant byte first.
- A value with `h` is hexadecimal.
- A sector has 2048 bytes.
- A *PTS* is a time of the 90 kHz clock.
- *Relative* sectors count from the first sector of the file that has the pointer.
- "Reserved" bytes are zero.
- **(?)** marks a field whose meaning is not sure. The value is the value that was seen on discs.
- **(P)** marks a meaning that comes only from the patent. JVC led the group that made the format, and the patent agrees with the values on discs. But a patent describes an example, so the final format can be different.

## 2 Structure

![From the disc to a pack](images/dvd-audio-structure.svg)

### 2.1 Files

All files are in the folder `AUDIO_TS`, in this order on the disc, one after the other.

| File | Contents |
| --- | --- |
| `AUDIO_PP.IFO` | Simple audio manager (SAMG): a list of all tracks for simple players |
| `AUDIO_TS.IFO` | Audio manager (AMG): the titles of the disc |
| `AUDIO_TS.VOB` | Menu. Optional |
| `AUDIO_TS.BUP` | Copy of `AUDIO_TS.IFO` |
| `AUDIO_SV.IFO`, `AUDIO_SV.VOB`, `AUDIO_SV.BUP` | Still pictures. Optional |
| `ATS_nn_0.IFO` | Audio title set (ATS) *nn*: its titles and tracks |
| `ATS_nn_1.AOB` to `ATS_nn_9.AOB` | Audio of the title set |
| `ATS_nn_0.BUP` | Copy of `ATS_nn_0.IFO` |
| `DVDAUDIO.MKB`, `DVDAUDIO.BUP` | Copy protection data. Optional. Not in this document |

- An AOB file has a maximum of 524 272 sectors. This size was seen on a disc. More audio goes into the next AOB file.
- `AUDIO_PP.IFO` has sector numbers of the disc. All other pointers are relative.
- A disc with a video part has the files of `VIDEO_TS` after the last file of `AUDIO_TS`.
- The file system is UDF with ISO 9660: see [dvd-filesystem.md](dvd-filesystem.md).

### 2.2 Logical parts

| Part | Meaning |
| --- | --- |
| Group | What the user selects: a list of titles that play one after the other. A maximum of 9 on a disc. Two groups can use the same title. In the usual layout, each group has its own title set |
| Title | One or more tracks with the same audio format. They play without a gap |
| Track (chapter) | One piece of music. A maximum of 99 in a group |
| Index | A part of a track. It has one or more cells. The numbers start at 1 in each track, to a maximum of 99. Optional |
| AOB | An audio stream. It can hold more than one track of the same format |

## 3 Audio packs

### 3.1 Pack

An AOB is an MPEG program stream. Each sector is one pack. A pack has a pack header and one packet of private stream 1 (`BDh`). There are no navigation packs.

| Part | First pack | Later packs |
| --- | --- | --- |
| Pack header | 14 bytes | 14 bytes |
| System header | 18 bytes | None |
| Data in the packet header | PTS and buffer size (8 bytes) | PTS (5 bytes) |
| Private header | Section 3.2 | Section 3.2 |
| Audio | To the end of the sector | To the end of the sector |

- The rate field of the pack header is 25 200, in units of 50 bytes/s.
- The buffer size is 10 × 1024 bytes.
- The PTS is the time of the first complete audio frame in the pack.
- The clock (SCR) starts at 0 and the PTS starts again at each title. The first PTS in an example is 585.
- The SCR of the first three packs increases by 43 885 units of 27 MHz for each pack. Later, it increases by the playing time of the audio in the pack. The value of pack 4 is not clear.

### 3.2 Private header

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Coding: `A0h` = LPCM, `A1h` = MLP (?) |
| 1 | 1 | Counter: 0 to 31, then 0 again. It is the number of the ISRC character in the next byte (P) |
| 2 | 1 | One character of the UPC/EAN or ISRC code, or 0 (P) |
| 3 | 1 | Number of header bytes after this field |
| 4 | 2 | Position of the first complete audio frame. It counts from the last byte of this field |
| 6 | 1 | Flags: see below. `10h` was seen for stereo and `00h` for surround |
| 7 | 1 | Sample size: group 1 in bits 7–4, group 2 in bits 3–0 |
| 8 | 1 | Sample rate: group 1 in bits 7–4, group 2 in bits 3–0 |
| 9 | 1 | Type of the channel layout in bits 3–0: always 0 (P) |
| 10 | 1 | Bits 7–5: bit shift of group 2 (P), section 3.6. Bits 4–0: channel assignment, section 3.4 |
| 11 | 1 | Dynamic range control. `80h` = no change (P) |
| 12 | … | Zero bytes to the end of the header |

Flags in byte 6 (P):

| Bits | Contents |
| --- | --- |
| 7 | 1 = the audio has emphasis |
| 6 | Reserved |
| 5 | 0 = a mix to stereo is permitted, 1 = not permitted |
| 4 | 1 = the number of the mix table is valid |
| 3–0 | Number of the mix table: section 3.7 |

| Code | Sample size | Sample rate |
| --- | --- | --- |
| 0 | 16 bits | 48 kHz |
| 1 | 20 bits | 96 kHz |
| 2 | 24 bits | 192 kHz |
| 8 | – | 44.1 kHz |
| 9 | – | 88.2 kHz |
| A | – | 176.4 kHz |
| F | Group not used | Group not used |

### 3.3 LPCM frames

| Sample rates | Samples of each channel in a frame | Stereo, 16 bits | Stereo, 20 bits | Stereo, 24 bits |
| --- | --- | --- | --- | --- |
| 44.1 and 48 kHz | 40 | 160 bytes | 200 bytes | 240 bytes |
| 88.2 and 96 kHz | 80 | 320 bytes | 400 bytes | 480 bytes |
| 176.4 and 192 kHz | 160 | 640 bytes | 800 bytes | 960 bytes |

- A frame is 75 PTS units in the 48 kHz family and 81.63 PTS units in the 44.1 kHz family.
- 16-bit samples are signed. The channels follow each other for each sample.
- The byte order of 20-bit and 24-bit samples, and the order of the two groups, are in [dvd-audio-programs.md](dvd-audio-programs.md), section 2.
- The maximum rate is 9.6 Mbit/s for LPCM and for MLP. Six channels with 96 kHz and 24 bits need 13.824 Mbit/s, so they are possible only with MLP.

### 3.4 Channel assignment

A stream with three or more channels always has two groups, also if all the channels have the same format. The groups let the less important channels use less space.

| Code | Group 1 | Group 2 |
| --- | --- | --- |
| 0 | C | – |
| 1 | L R | – |
| 2 | L R | S |
| 3 | L R | Ls Rs |
| 4 | L R | LFE |
| 5 | L R | LFE S |
| 6 | L R | LFE Ls Rs |
| 7 | L R | C |
| 8 | L R | C S |
| 9 | L R | C Ls Rs |
| 10 | L R | C LFE |
| 11 | L R | C LFE S |
| 12 | L R | C LFE Ls Rs |
| 13 | L R C | S |
| 14 | L R C | Ls Rs |
| 15 | L R C | LFE |
| 16 | L R C | LFE S |
| 17 | L R C | LFE Ls Rs |
| 18 | L R Ls Rs | LFE |
| 19 | L R Ls Rs | C |
| 20 | L R Ls Rs | C LFE |

L = left, R = right, C = centre, S = one surround channel, Ls and Rs = left and right surround.

Rules for the groups:

| Item | Group 1 | Group 2 |
| --- | --- | --- |
| Channels | 1 to 4. It has L and R, but not in mono | 0 to 4 |
| Sample rate | 48 or 44.1 kHz | The same |
| | 96 or 88.2 kHz | The same, or half |
| | 192 or 176.4 kHz: only mono or stereo | Not permitted |
| Sample size | 16, 20 or 24 bits | The same, or smaller |

If the sample rates are different, each sample of group 2 has the same time as a sample of group 1.

For example, L, R and C with 96 kHz and 24 bits, and LFE, Ls and Rs with 48 kHz and 16 bits, need 9.216 Mbit/s.

### 3.5 MLP

MLP is a lossless compression. A packet with MLP also has a decoding time (DTS), approximately 1 ms before the PTS. The packing of MLP is in [dvd-audio-programs.md](dvd-audio-programs.md), section 3.

### 3.6 Bit shift

![A bit shift of two bits](images/dvd-audio-bit-shift.svg)

Group 2 frequently has a low level, so its highest bits have no information. The bit shift uses this space:

1. The studio shifts the samples of group 2 up by 1 to 4 bits, and then cuts them to the smaller sample size.
2. The disc stores the number of bits.
3. The player shifts the samples down by the same number.

Two bits need a peak level of less than −12 dB, and they give 12 dB more dynamic range. The bit shift is only for group 2 of LPCM, and only if its sample size is smaller than that of group 1. Each track can have a different value. The value is in each audio pack (section 3.2) and in the record of the track (section 6.2).

### 3.7 Mix to stereo

A disc can tell the player how to make stereo from more channels:

```math
\begin{aligned}
L_{mix} &= \alpha_0 L + \alpha_1 R + \alpha_2 C + \alpha_3 L_s + \alpha_4 R_s + \alpha_5 \mathit{LFE} \\
R_{mix} &= \beta_0 L + \beta_1 R + \beta_2 C + \beta_3 L_s + \beta_4 R_s + \beta_5 \mathit{LFE}
\end{aligned}
```

- With one surround channel, S uses the coefficients of Ls.
- A coefficient can be negative. This inverts the phase of the channel.
- The smallest step is 0.2 dB.
- A title set has 16 tables of coefficients: see section 6.1. Each track has the number of its table.

**Table, 18 bytes.** The order of the coefficients is our conclusion from a table of a disc, which had these bytes: `00 00 1E FF FF 1E 2D 2D 3C FF FF 3C 4B 4B 00 00`.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Phase: one bit for each coefficient (?) |
| 2 | 12 | Six pairs of coefficients, for L, R, C, Ls, Rs and LFE. The first byte of a pair is *α*, the second byte is *β* (?) |
| 14 | 4 | Reserved (?) |

A coefficient byte *n* gives a level of −0.2 × *n* dB, and `FFh` is off (?). The table of the example thus means:

| Channel | Level in the left output | Level in the right output |
| --- | --- | --- |
| L | −6 dB | Off |
| R | Off | −6 dB |
| C | −9 dB | −9 dB |
| Ls | −12 dB | Off |
| Rs | Off | −12 dB |
| LFE | −15 dB | −15 dB |

A disc can also have a stereo version and a surround version of the same track. The player then selects one of them, and does not mix.

## 4 AUDIO_PP.IFO

The file always has 131 072 bytes: 8 equal copies of a block of 16 384 bytes. A block has a header and one record for each track, in the order of the groups. Thus a block has space for 314 tracks.

Header:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 12 | `DVDAUDIOSAPP` |
| 12 | 2 | Number of tracks |
| 14 | 2 | Version: `0012h` |

Track record, 52 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Reserved |
| 2 | 1 | Group: 1 to 9 |
| 3 | 1 | Track in the group: 1 to 99 |
| 4 | 4 | First PTS of the track |
| 8 | 4 | Length of the track in PTS units. 0 for a video track |
| 12 | 4 | Reserved |
| 16 | 1 | `C8h` for the first track of a group, `48h` for the other tracks |
| 17 | 1 | Sample size: the code in bits 7–4, then `Fh` |
| 18 | 1 | Sample rate: the code in bits 7–4, then `Fh` |
| 19 | 1 | 0 = one channel, 1 = two channels. Probably the channel assignment (?) |
| 20 | 20 | Reserved |
| 40 | 4 | First sector of the track on the disc |
| 44 | 4 | The same value again |
| 48 | 4 | Last sector of the track on the disc |

A track in the video part of the disc has `0249h` as its first PTS, and zero in bytes 17 to 19.

## 5 AUDIO_TS.IFO

The file has 3 sectors when the disc has no menu and no still pictures. The sectors for the menu and the text are in [dvd-audio-programs.md](dvd-audio-programs.md), section 4.

### 5.1 Sector 1: the manager

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 12 | `DVDAUDIO-AMG` |
| 12 | 4 | Last sector of the manager, with its menu and its copy. Relative |
| 16 | 12 | Reserved |
| 28 | 4 | Last sector of this file. Relative |
| 32 | 2 | Version: `0012h` |
| 34 | 4 | Reserved |
| 38 | 2 | Number of volumes |
| 40 | 2 | Number of this volume |
| 42 | 1 | Disc side |
| 43 | 4 | Reserved |
| 47 | 1 | 1 = play when the disc starts (?) |
| 48 | 4 | First sector of `AUDIO_SV.IFO`, or 0. Relative |
| 52 | 10 | Reserved |
| 62 | 1 | Number of video title sets in the audio part |
| 63 | 1 | Number of groups, with a group of video tracks |
| 64 | 64 | Reserved |
| 128 | 4 | Last byte of this table: `07FFh` |
| 132 | … | Zero on a disc without a menu (?). The programs always write two pointers here: see [dvd-audio-programs.md](dvd-audio-programs.md), section 4.1 |

### 5.2 Sector 2: all titles

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Number of titles, with the linked video titles |
| 2 | 2 | Last byte of this table |
| 4 | … | A record of 14 bytes for each audio title, then for each linked video title |

Record of an audio title:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Bits 7–4: 8, or `Ch` for the last title of a group on a disc with a menu. Bits 3–0: the group |
| 1 | 1 | Number of tracks |
| 2 | 2 | Reserved |
| 4 | 4 | Length in PTS units |
| 8 | 1 | Group |
| 9 | 1 | Title in the group |
| 10 | 4 | First sector of `ATS_nn_0.IFO`. Relative |

Record of a linked video title:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Bits 7–4: 4 for the last title of the group, 0 for the other titles. Bits 3–0: the group |
| 1 | 1 | Number of chapters |
| 2 | 1 | Number of chapters that the player shows |
| 3 | 1 | Reserved |
| 4 | 4 | Length in PTS units |
| 8 | 1 | Video title set |
| 9 | 1 | Title in the video title set |
| 10 | 4 | First sector of `VTS_nn_0.IFO`. Relative |

### 5.3 Sector 3: audio titles

The layout is the same as in sector 2, but only the audio titles have a record. The number of titles still includes the linked video titles. Bits 7–4 of the first byte of a record are always 8.

## 6 ATS_nn_0.IFO

The file usually has 2 sectors.

### 6.1 Sector 1: the title set

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 12 | `DVDAUDIO-ATS` |
| 12 | 4 | Last sector of the title set, with its copy. Relative |
| 16 | 12 | Reserved |
| 28 | 4 | Last sector of this file. Relative |
| 32 | 2 | Version: `0012h` |
| 34 | 94 | Reserved |
| 128 | 4 | Last byte of this table |
| 132 | 60 | Reserved |
| 192 | 4 | First sector of the video title set, if the title set uses one (P). Relative |
| 196 | 4 | First sector of the AOB files. Relative |
| 200 | 4 | Reserved |
| 204 | 4 | Sector of the title table. Relative |
| 208 | 48 | Reserved |
| 256 | 128 | Audio formats: 8 records of 16 bytes |
| 384 | 288 | Mix to stereo (section 3.7): 16 tables of 18 bytes (P) |
| 672 | 32 | Reserved |
| 704 | 2 | Format of the still pictures: section 7.2 (P) |

Audio format record:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Coding: 0 = LPCM, 1 = MLP (?) |
| 1 | 1 | Reserved |
| 2 | 1 | Sample size, as in section 3.2 |
| 3 | 1 | Sample rate, as in section 3.2 |
| 4 | 1 | Bits 7–5: type of the channel layout, always 0 (P). Bits 4–0: channel assignment |
| 5 | 11 | Reserved |

### 6.2 Sector 2: the title table

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Number of titles |
| 2 | 2 | Reserved |
| 4 | 4 | Last byte of this table |
| 8 | … | A record of 8 bytes for each title: the category (4 bytes), then the position of the title in this sector (4 bytes) |

Category. For example, `81000000h` is title 1 and `82000000h` is title 2:

| Bits | Contents |
| --- | --- |
| 31 | 1 = the player can start here |
| 30–24 | Number of the title |
| 23–22 | Block of versions of the same title: 0 = no block, 1 = first in the block, 3 = last in the block (P) |
| 21–20 | Difference in the block: 1 = coding, 2 = number of channels, 3 = both (P) |
| 19–16 | 0 = one or two channels, 1 = more channels (P) |
| 15–8 | Coding, as in section 6.1 (P) |
| 7–0 | Reserved |

A block is for a title that has, for example, a stereo version and a surround version. The player selects one of them.

Each title has a header, a record for each track, and a record for each cell.

Title header:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | `0000h` (?) |
| 2 | 1 | Number of tracks |
| 3 | 1 | Number of cells (P). It was equal to the number of tracks |
| 4 | 4 | Length in PTS units |
| 8 | 2 | Reserved (P) |
| 10 | 2 | Position of the track records, from the start of the title header: `0010h` (P) |
| 12 | 2 | Position of the cell records, from the start of the title header: 16 + 20 × number of tracks (P) |
| 14 | 2 | Zero without still pictures. With still pictures, the position of the table in section 6.3 |

The title header has 16 bytes. The open description of section 10 has two more bytes, but the patent and the programs do not.

Track record, 20 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 4 | Contents of the track: see below |
| 4 | 1 | First cell of the track |
| 5 | 1 | Reserved |
| 6 | 4 | First PTS |
| 10 | 4 | Length in PTS units |
| 14 | 4 | Length of the pause in PTS units (P) |
| 18 | 2 | Reserved |

Contents of the track. For example, `C0100000h` was seen for the first track of a title, and `00100000h` for the other tracks:

| Bits | Contents |
| --- | --- |
| 31 | Relation to the track before (P). 1 for the first track |
| 30 | 1 = the clock starts again at this track (P) |
| 29–27 | Number of the audio format record (P): section 6.1 |
| 26–24 | Bit shift of group 2 (P) |
| 23–22 | Reserved |
| 21–16 | Mix to stereo: the same bits as bits 5–0 of byte 6 in section 3.2 (P) |
| 15–0 | One flag for each type of real-time information, for example text (P) |

Cell record, 12 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Index number: 1 or more |
| 1 | 1 | Type (P). Bits 7–6: 0 = audio, 1 = audio with real-time information, 2 = silence, 3 = only a picture. Bits 3–0: 1 = a highlight of the music |
| 2 | 2 | Reserved |
| 4 | 4 | First sector of the cell, from the start of the first AOB file |
| 8 | 4 | Last sector of the cell, from the start of the first AOB file |

### 6.3 Still picture lists

A title with still pictures has one more table after its cell records (P). It gives a list of pictures to each track.

First, a record of 6 bytes for each track:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Number of the picture set: 1 to 99 |
| 1 | 1 | Display mode. Bits 3–2: 0 = at a fixed time (slide show), 1 = the user turns the pages. Bits 1–0: 0 = in sequence, 1 = random, 3 = shuffle |
| 2 | 2 | First byte of the display list of this track |
| 4 | 2 | Last byte of the display list of this track |

Then the display lists. A list has a maximum of 99 records of 10 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Number of the picture. Reserved for a random order |
| 1 | 1 | Reserved |
| 2 | 1 | Button that is selected when the picture starts |
| 3 | 1 | Track that plays when the picture starts. Reserved if the user turns the pages |
| 4 | 4 | Time of the picture in PTS units, from the first PTS |
| 8 | 1 | Start effect: the mode in bits 7–4, the length in bits 3–0 |
| 9 | 1 | End effect: the mode in bits 7–4, the length in bits 3–0 |

| Mode | Effect |
| --- | --- |
| 0 | Cut |
| 1 | Fade |
| 2 | Dissolve |
| 3, 4, 5, 6 | Wipe from the top, the bottom, the left, the right |
| 7, 8 | Diagonal wipe from the left, the right |

The patent does not give the unit of the length.

## 7 Which table a player uses

| Player | Tables |
| --- | --- |
| Simple audio player | `AUDIO_PP.IFO` |
| DVD-Audio player | `AUDIO_TS.IFO` and `ATS_nn_0.IFO` |
| DVD-Video player | Only the folder `VIDEO_TS` |

A disc for all players has the same music in `AUDIO_TS` and `VIDEO_TS`. See [dvd-video.md](dvd-video.md) for the video part.

### 7.1 Types of player

| Type | What it plays |
| --- | --- |
| Simple audio player | The list in `AUDIO_PP.IFO`, with a maximum of 314 tracks |
| Audio player | The titles in sector 3 of `AUDIO_TS.IFO` |
| Audio player with video, universal player | The titles in sector 2 of `AUDIO_TS.IFO`, the menu, the pictures and the video |

The sound of a video title can be for all players or only for players with video. If a group has a video title that an audio player cannot play, then all of its titles must be of this type.

### 7.2 Still pictures, text and video

| Part | Rules |
| --- | --- |
| Still pictures | The player reads a set of pictures into its memory before the music starts, so the music does not stop. The disc or the user changes the picture. The order is fixed or random. Fade, dissolve and wipe are optional |
| Text for the full disc | Optional. If it exists, it has the names of the album, the groups and the tracks |
| Text with the music | Optional, for example the words of a song. It can change each second, in a maximum of 8 languages |
| Video | The rules of DVD-Video, but with a maximum of two audio streams, and one of them is LPCM. There is no parental control, no region and no interactive command |

The text uses ISO 8859-1, or Music Shift JIS for Japanese.

| Item | Value |
| --- | --- |
| Pictures in a set | A maximum of 99, and approximately 2 MB |
| Effect of a new set | The player stops the sound during the load |
| Order of the pictures | In sequence, or random |
| Change of the picture | At a fixed time, or by the user |
| Text page | 4 lines of 30 characters, or 2 lines of 15 Japanese characters |
| Text of one language | A maximum of 64 KB |
| Second audio stream | Optional, for example Dolby Digital. The first stream is LPCM or MLP |

Format of the still pictures (P):

| Bits | Contents |
| --- | --- |
| 15–14 | 0 = MPEG-1, 1 = MPEG-2 |
| 13–12 | 0 = 525 lines and 60 Hz, 1 = 625 lines and 50 Hz |
| 11–10 | 0 = 4:3, 3 = 16:9 |
| 9–8 | For 16:9 on a 4:3 screen: 2 = only letterbox, 3 = not given |
| 5–3 | 0 = 720 × 480 or 720 × 576 pixels |
| Other bits | Reserved |

### 7.3 AUDIO_SV.IFO and AUDIO_SV.VOB

`AUDIO_SV.IFO` has the picture sets of the disc (P):

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 12 | Identifier |
| 12 | 2 | Number of picture sets |
| 14 | 2 | Reserved |
| 16 | 4 | Start of the pictures |
| 20 | 4 | End of the pictures |
| 24 | 8 | Attributes of the pictures: 4 records of 2 bytes |
| 32 | 64 | Colors of the sub-pictures: 16 records of 4 bytes |
| 96 | 792 | Picture sets: 99 records of 8 bytes |
| 888 | … | Addresses of the pictures |

`AUDIO_SV.VOB` has one object for each picture. An object has these packs:

1. One highlight pack, for the buttons. It is there also when the picture has no buttons.
2. Sub-picture packs, for the shapes of the buttons. Optional, for a maximum of 3 sub-pictures.
3. Packs with one picture in MPEG format.

The highlight data has 694 bytes: general data (22 bytes), 3 color records of 8 bytes and 36 button records of 18 bytes. This is the size and the structure of the highlight data in [dvd-video.md](dvd-video.md), section 6.2. A button has one command.

The values that programs use, and the fields of a picture set, are in [dvd-audio-programs.md](dvd-audio-programs.md), section 5.

## 8 Limits

| Item | Maximum |
| --- | --- |
| Groups | 9 |
| Tracks in a group | 99 |
| Indexes in a track | 99 |
| Titles on a disc | 99 |
| AOB files in a title set | 9 |
| Audio formats in a title set | 8 |
| Sample size | 24 bits |
| Sample rate | 192 kHz |
| Channels | 6, or 2 with 176.4 and 192 kHz |
| Audio rate | 9.6 Mbit/s |

## 9 Not in this document

- The menu tables, the text tables and the packing of MLP: see [dvd-audio-programs.md](dvd-audio-programs.md).
- The compression of MLP.
- The copy protection of DVD-Audio.

## 10 Sources

- [Unofficial DVD-Audio Specification](https://dvd-audio.sourceforge.io/spec/), DVD-Audio Tools project: an open description from the analysis of discs.
- [DVD Technical Guide](https://www.cdrinfo.com/d7/content/dvd-technical-guide) by the research department of Pioneer, chapter 5: the channel groups, the bit shift, the mix to stereo, the pictures and the text.
- Patent [JP 3832747](https://patents.google.com/patent/JP3832747B2/en) of JVC: the bits of the private header and of the title set, the title header and the still pictures. These fields have the mark (P).
- Appendix B of the manual of DVD-Audio Creator, Sonic Solutions: the groups, the types of player, the size of the mix tables, the picture sets and the text pages.
