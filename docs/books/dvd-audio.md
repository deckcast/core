# DVD-Audio

This document describes a DVD-Audio disc: the files, the audio packs and the navigation tables.

DeckCast wrote this document. It is not the DVD-Audio book of the DVD Forum, and we did not read that book. The sources are an open description from the analysis of discs and a technical guide of Pioneer: see section 10. They do not explain all the fields.

## 1 Conventions

- Positions are decimal, from 0. Numbers have the most significant byte first.
- A value with `h` is hexadecimal.
- A sector has 2048 bytes.
- A *PTS* is a time of the 90 kHz clock.
- *Relative* sectors count from the first sector of the file that has the pointer.
- "Reserved" bytes are zero.
- **(?)** marks a field whose meaning is not sure. The value is the value that was seen on discs.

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
| Group | What the user selects, for example an album. A maximum of 9 on a disc. A group is one title set |
| Title | One or more tracks with the same audio format. They play without a gap |
| Track (chapter) | One piece of music. A maximum of 99 in a group |
| Index | A part of a track. It has one or more cells. The numbers start at 1 in each track. Optional |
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
| 1 | 1 | Counter: 0 to 31, then 0 again |
| 2 | 2 | Number of header bytes after this field |
| 4 | 2 | Position of the first complete audio frame. It counts from the last byte of this field |
| 6 | 1 | `10h` for stereo, `00h` for surround (?) |
| 7 | 1 | Sample size: group 1 in bits 7–4, group 2 in bits 3–0 |
| 8 | 1 | Sample rate: group 1 in bits 7–4, group 2 in bits 3–0 |
| 9 | 1 | `00h` (?) |
| 10 | 1 | Channel assignment: section 3.4 |
| 11 | 1 | `80h` (?) |
| 12 | … | Zero bytes to the end of the header |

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
- The byte order of 20-bit and 24-bit samples is not in our sources.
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

MLP is a lossless compression. A packet with MLP also has a decoding time (DTS), approximately 1 ms before the PTS. Our sources do not describe the packing of MLP.

### 3.6 Bit shift

![A bit shift of two bits](images/dvd-audio-bit-shift.svg)

Group 2 frequently has a low level, so its highest bits have no information. The bit shift uses this space:

1. The studio shifts the samples of group 2 up by 1 to 4 bits, and then cuts them to the smaller sample size.
2. The disc stores the number of bits.
3. The player shifts the samples down by the same number.

Two bits need a peak level of less than −12 dB, and they give 12 dB more dynamic range. The bit shift is only for group 2 of LPCM, and only if its sample size is smaller than that of group 1. Each track can have a different value. Our sources do not give the position of the value on the disc.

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
- Each track can have different coefficients. They are in the title set: see section 6.1.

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

The file has 3 sectors when the disc has no menu and no still pictures. This document does not describe the sectors after the third sector.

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
| 132 | … | Zero on a disc without a menu |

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
| 128 | 4 | Last byte of this table (?) |
| 132 | 64 | Reserved |
| 196 | 4 | First sector of the AOB files. Relative |
| 200 | 4 | Reserved |
| 204 | 4 | Sector of the title table. Relative |
| 208 | 48 | Reserved |
| 256 | 128 | Audio formats: 8 records of 16 bytes |
| 384 | 256 | Mix to stereo (section 3.7): 16 records of 16 bytes. The layout is not known |

Audio format record:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | `0000h` = LPCM, `0100h` = MLP (?) |
| 2 | 1 | Sample size, as in section 3.2 (?) |
| 3 | 1 | Sample rate, as in section 3.2 (?) |
| 4 | 1 | Channel assignment (?) |
| 5 | 1 | `00h` (?) |
| 6 | 10 | Reserved |

### 6.2 Sector 2: the title table

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Number of titles |
| 2 | 2 | Reserved |
| 4 | 4 | Last byte of this table |
| 8 | … | A record of 8 bytes for each title: 4 bytes such as `81000000h` for title 1 and `82000000h` for title 2 (?), then the position of the title in this sector (4 bytes) |

Each title has a header, a record for each track, and a sector record for each track.

Title header:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | `0000h` (?) |
| 2 | 1 | Number of tracks |
| 3 | 1 | Number of tracks again |
| 4 | 4 | Length in PTS units |
| 8 | 4 | `00000000h` (?) |
| 12 | 2 | `0010h` (?) |
| 14 | 2 | Position of the sector records, from the start of the title header |
| 16 | 2 | `0000h` (?) |

Track record, 20 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | `C010h` for the first track, `0010h` for the other tracks (?) |
| 2 | 2 | Reserved |
| 4 | 1 | Track in the title |
| 5 | 1 | Reserved |
| 6 | 4 | First PTS |
| 10 | 4 | Length in PTS units |
| 14 | 6 | Reserved |

Sector record, 12 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 4 | `01000000h` (?) |
| 4 | 4 | First sector of the track, from the start of the first AOB file |
| 8 | 4 | Last sector of the track, from the start of the first AOB file |

## 7 Which table a player uses

| Player | Tables |
| --- | --- |
| Simple audio player | `AUDIO_PP.IFO` |
| DVD-Audio player | `AUDIO_TS.IFO` and `ATS_nn_0.IFO` |
| DVD-Video player | Only the folder `VIDEO_TS` |

A disc for all players has the same music in `AUDIO_TS` and `VIDEO_TS`. See [dvd-video.md](dvd-video.md) for the video part.

### 7.1 Still pictures, text and video

| Part | Rules |
| --- | --- |
| Still pictures | The player reads a set of pictures into its memory before the music starts, so the music does not stop. The disc or the user changes the picture. The order is fixed or random. Fade, dissolve and wipe are optional |
| Text for the full disc | Optional. If it exists, it has the names of the album, the groups and the tracks |
| Text with the music | Optional, for example the words of a song. It can change each second, in a maximum of 8 languages |
| Video | The rules of DVD-Video, but with a maximum of two audio streams, and one of them is LPCM. There is no parental control, no region and no interactive command |

The text uses ISO 8859-1, or Music Shift JIS for Japanese.

## 8 Limits

| Item | Maximum |
| --- | --- |
| Groups | 9 |
| Tracks in a group | 99 |
| Titles on a disc | 99 |
| AOB files in a title set | 9 |
| Audio formats in a title set | 8 |
| Sample size | 24 bits |
| Sample rate | 192 kHz |
| Channels | 6, or 2 with 176.4 and 192 kHz |
| Audio rate | 9.6 Mbit/s |

## 9 Not in this document

- The menu tables, the still pictures and the packing of MLP: our sources do not describe them.
- The copy protection of DVD-Audio.

## 10 Sources

- [Unofficial DVD-Audio Specification](https://dvd-audio.sourceforge.io/spec/), DVD-Audio Tools project: an open description from the analysis of discs.
- [DVD Technical Guide](https://www.cdrinfo.com/d7/content/dvd-technical-guide) by the research department of Pioneer, chapter 5: the channel groups, the bit shift, the mix to stereo, the pictures and the text.
