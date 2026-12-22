# DVD-Audio: facts from open source programs

This document fills the gaps of [dvd-audio.md](dvd-audio.md). All of its facts come from the source code of programs that write or play DVD-Audio discs.

We read the programs only to learn the format. This document has no code from them, and the words and the tables are ours. A programmer who must not know the code of these programs can use [dvd-audio.md](dvd-audio.md) alone.

## 1 Sources and conventions

| Mark | Program | What it does | Licence |
| --- | --- | --- | --- |
| **[A]** | [dvda-author](https://github.com/fabnicol/dvda-author), the current source and the versions of 2005 and 2009 | Writes and reads DVD-Audio discs | GPL-3.0-or-later. The old versions: GPL-2.0-or-later |
| **[R]** | [libdvdread](https://www.videolan.org/developers/libdvdnav.html) 7.1.1 | Reads the tables of a disc | GPL-2.0-or-later |
| **[V]** | [VLC](https://www.videolan.org/vlc/) 3.0.21 | Plays LPCM audio | LGPL-2.1-or-later |

- Each fact has the mark of its program. A fact with two marks is safer.
- **(?)** marks a meaning that is not sure, or a value for which the programs do not agree.
- The other conventions are the same as in [dvd-audio.md](dvd-audio.md).
- The programs also come from the analysis of discs. They are not the official book.

## 2 Order of the LPCM samples

The samples are in blocks. A block has **two** sample times of all channels, *t*0 and *t*1. **[A] [V]**

1. Group 2 comes first, and then group 1. A disc with one or two channels has only group 1.
2. In a group, first come the high 16 bits of each sample, most significant byte first: all channels at *t*0, and then all channels at *t*1.
3. Then come the remaining low bits, in the same order. 16-bit samples have none.

Example for a block of 24-bit stereo, 12 bytes. H, M and L are the high, middle and low bytes:

| Byte | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Time | *t*0 | *t*0 | *t*0 | *t*0 | *t*1 | *t*1 | *t*1 | *t*1 | *t*0 | *t*0 | *t*1 | *t*1 |
| Channel | L | L | R | R | L | L | R | R | L | R | L | R |
| Part | H | M | H | M | H | M | H | M | L | L | L | L |

Example for a block of 24-bit audio with 6 channels and channel assignment 20, 36 bytes:

| Bytes | Group | Contents |
| --- | --- | --- |
| 0–7 | 2 | H and M of C and LFE at *t*0, then at *t*1 |
| 8–11 | 2 | L of C and LFE at *t*0, then at *t*1 |
| 12–27 | 1 | H and M of L, R, Ls and Rs at *t*0, then at *t*1 |
| 28–35 | 1 | L of L, R, Ls and Rs at *t*0, then at *t*1 |

- The channel assignment sets the group of each channel, so it changes the order of the bytes. A writer must use the order of the assignment that it stores. The byte tables of [A] fit these assignments:

| Channels | 16 bits | 24 bits |
| --- | --- | --- |
| 3 | 7 | 7 |
| 4 | 3 | 3 |
| 5 | 14 | 14 |
| 6 | 17 | 20 |

- 20-bit samples: a block of one channel has 5 bytes, so two samples share one byte for their low bits. The high 4 bits of that byte are probably for *t*0 (?). **[V]** The code of [V] for *t*1 reads after the end of the group, so it is not a proof. [A] does not write 20 bits.
- The groups can have different sample sizes. **[V]** No program supports groups with different sample rates.
- Unused space at the end of the last pack of a title has a padding packet (`BEh`). **[A]**

## 3 MLP packs

**[A]** writes MLP in this way:

| Item | First pack of a title | Later packs |
| --- | --- | --- |
| Bytes before the audio | 64 | 43 |
| Audio bytes | 1984 | 2005 |
| Packet header | PTS, DTS and buffer size | PTS and DTS |

- The private header has 10 bytes. Byte 0 is `A1h`. Bytes 1 to 5 are the same as for LPCM. Byte 3 is 6.
- Bytes 6 to 9 have no known meaning. [A] writes zero, and its comments show `FFh` and small numbers from discs (?).
- The pointer in bytes 4 and 5 gives the first MLP frame that starts in the pack.
- The MLP data follows without a change, and frames can continue in the next pack.
- A frame has 40, 80 or 160 samples for each channel, as in LPCM.
- DTS is the time of the frame plus 23 units. PTS is one frame later than DTS. The number 23 changes between authoring programs: another program uses 584.
- [A] starts a new title for each MLP track. This is a choice of the program (?).
- [A] writes its own estimate for the SCR of MLP packs. The real rule is not known.
- The audio format record has coding 1, and the sample size and the sample rate as for LPCM. **[A] [R]** Coding 5 was also seen, probably for DTS. **[R]**

## 4 AUDIO_TS.IFO: more fields

### 4.1 Pointers in sector 1

All positions are relative sectors, as 4 bytes. Compare them with section 3.1 of [dvd-video.md](dvd-video.md).

| Pos | Contents |
| --- | --- |
| 192 | First sector of `AUDIO_TS.VOB`, or 0 without a menu **[A]** |
| 196 | Table of all titles: always 1 **[A]** |
| 200 | Table of audio titles: always 2 **[A]** |
| 204 | Menu table: 3, or 0 without a menu **[A]** |
| 212 | Text table: after the tables above, or 0 without text **[A]** |
| 256 | 2 bytes. Video attributes of the menu, for example `5300h`. The bits are the same as for still pictures **[A]** |
| 340 | `00010000h` with a menu (?). Probably the number of sub-pictures of the menu **[A]** |
| 348 | `00018001h` if the menu has LPCM sound (?) **[A]** |

[A] always writes positions 196 and 200, also for a disc without a menu.

### 4.2 Menu table

The menu table is the list of menu program chains of DVD-Video, with languages: see sections 3.5 and 4 of [dvd-video.md](dvd-video.md). **[A]** Only these values are special:

| Item | Value |
| --- | --- |
| Number of languages | 1, for example `en` |
| Menus that exist | `80h`, the title menu |
| Type of the first menu | `82h` |
| Next and previous program chain | The next and the previous menu page |
| Cells | One in each menu |

### 4.3 Text table

The text table starts with this header. It looks the same as the text table of DVD-Video. **[A] [R]**

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 12 | `DVDATXTDT-MG` |
| 12 | 2 | Unknown |
| 14 | 2 | Number of languages |
| 16 | 4 | Last byte of the table |
| 20 | … | A record of 8 bytes for each language |

Language record:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Language: two letters |
| 2 | 1 | Reserved |
| 3 | 1 | Characters: `01h` = ISO 646, `10h` = JIS, `11h` = ISO 8859-1, `12h` = Shift JIS **[R]** |
| 4 | 4 | Position of the text of this language in the table |

The text of a language has lists of items, and then all the strings. An item has 8 bytes. It has the level (1 = disc, 2 = group, 3 = track), the kind of text (`38h` = music, `40h` = song) and the position of its string (?). [A] writes the byte `09h` after each string. [A] writes this table only for a disc with one group, and its positions have only one byte, so we cannot give the complete structure.

## 5 Still pictures

### 5.1 AUDIO_SV.IFO

The layout is in section 7.3 of [dvd-audio.md](dvd-audio.md). These are the values:

| Pos | Len | Value |
| --- | --- | --- |
| 0 | 12 | `DVDAUDIOASVS` **[A] [R]** |
| 14 | 2 | Version: `0012h` **[A] [R]** |
| 16 | 4 | `2`. Probably the first sector of `AUDIO_SV.VOB`, from the start of `AUDIO_SV.IFO` (?) **[A] [R]** |
| 20 | 4 | Last sector of `AUDIO_SV.VOB`, from its start **[A] [R]** |
| 24 | 2 | Attributes, for example `5300h` or `4300h`: section 7.2 of [dvd-audio.md](dvd-audio.md) **[A]** |
| 32 | 64 | Colors: 0, Y, Cr, Cb. An unused color is `00108080h` **[A]** |

[R] puts the colors at position 24. The patent and [A] put them at 32, and the sizes of all the fields agree only with 32.

Record of a picture set, 8 bytes: **[A] [R]**

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Number of pictures |
| 1 | 1 | Unknown |
| 2 | 2 | Number of the first picture of the set. The count starts at 1 for the disc |
| 4 | 4 | First sector of the set in `AUDIO_SV.VOB` |

The address of a picture has 2 bytes. Bits 14–0 are its first sector. According to [R], they count from the start of the set, and bit 15 has no effect. [A] writes the count from the start of the file, but zero for the first picture of each set (?). The two are equal for the first set.

A set has a maximum of 1024 sectors (2 MB). **[A]**

### 5.2 Display lists in ATS_nn_0.IFO

- Position 14 of the title header gives the position of the table of section 6.3 of [dvd-audio.md](dvd-audio.md), or 0 without still pictures. **[A] [R]**
- The table starts directly after the cell records. **[A] [R]** With one cell for each track, this is position 16 + 32 × number of tracks.
- The first byte and the last byte of a list count from the start of this table. The first list thus starts at 6 × number of tracks. **[A] [R]**
- The number of the picture starts at 1 in each set. **[R]**
- The time is 0 if the user turns the pages. **[A] [R]**
- Tracks can share a picture set. **[R]**

## 6 Mix to stereo

- [A] writes a table of 18 bytes: two zero bytes, the pairs for L, R, C, Ls, Rs and LFE, and zero bytes to the end. This confirms the order in section 3.7 of [dvd-audio.md](dvd-audio.md).
- [R] has a table of 16 bytes with the order L, R, C, LFE, Ls and Rs. This does not agree with the patent, and gives an improbable result for the example in section 3.7.
- [A] uses these levels for a coefficient byte *n*:

| *n* | Level |
| --- | --- |
| `00h` to `C7h` | Approximately −0.2 × *n* dB |
| `C8h` to `FEh` | Steps of 0.4 dB, from approximately −40 dB to −62 dB |
| `FFh` | Off |

- Some discs from authoring programs have mix coefficients in the reserved bytes 20 to 39 of a track record in `AUDIO_PP.IFO`. **[R]**
- Byte 19 of that record is the channel assignment (?). **[A]**

## 7 What is still open

- The complete text table, and the text with the music.
- Bytes 6 to 9 of the MLP private header, and the clock of MLP packs.
- 20-bit samples, and groups with different sample rates.
- The phase bits of the mix tables.
- DVD-VR: we found no open source program that writes DVD-VR, and only one that reads it. [dvd-vr.md](dvd-vr.md) already has its facts.
