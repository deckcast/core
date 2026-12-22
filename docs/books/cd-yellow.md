# Yellow: CD-ROM and CD-ROM XA

This document describes how a CD holds data: the sectors, the error correction, the scrambler, the track rules and the XA extension.

DeckCast wrote this document. It is not the Yellow Book of Philips and Sony. The sources are in section 9. The disc, the channel code and the sub-channels are the same as for an audio CD: see [cd-red.md](cd-red.md).

## 1 Conventions

- Byte positions start at 0. "n–m" includes n and m.
- A sector takes the space of one frame of audio: 2352 bytes, 1/75 s.
- The logical sector number (LSN) is the absolute time in frames minus 150. LSN 0 is at 00:02:00.

## 2 The sector

![The sectors of a CD: 2352 bytes each](images/cd-rom-sectors.svg)

All sectors start with the same 16 bytes:

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 12 | Sync | 00h, ten times FFh, 00h |
| 12 | 3 | Address | Absolute time: minutes, seconds, frames (BCD) |
| 15 | 1 | Mode | 0, 1 or 2 |

In the lead-in, the minutes of the address have A0h added. The address agrees with the Q channel with a tolerance of ± 1 s.

### 2.1 Mode 0

Bytes 16–2351 are zero.

### 2.2 Mode 1

| Pos | Len | Field |
| --- | --- | --- |
| 16 | 2048 | User data |
| 2064 | 4 | EDC over bytes 0–2063 |
| 2068 | 8 | Zero |
| 2076 | 172 | P parity |
| 2248 | 104 | Q parity |

### 2.3 Mode 2

Bytes 16–2351 are 2336 bytes of user data without more protection. CD-ROM XA and CD-i divide this area again (section 6).

## 3 Error detection (EDC)

- The EDC is a 32-bit CRC. Its polynomial is:

  ```math
  P(x) = (x^{16} + x^{15} + x^2 + 1)(x^{16} + x^2 + x + 1)
  ```

- The calculation starts with 0. It uses the least significant bit of each byte first. There is no final inversion.
- The least significant byte of the result is first on the disc.
- With the bits in reverse order, the polynomial is D8018001h.

## 4 Error correction (ECC)

![The parity of a CD-ROM sector, for one half of each word](images/cd-rom-parity.svg)

The ECC is a Reed-Solomon product code over GF(2⁸), with the polynomial x⁸ + x⁴ + x³ + x² + 1. It protects bytes 12–2351.

1. Put the bytes in pairs, from byte 12. This gives 1170 words. Do the calculation two times: for the first bytes and for the second bytes of the words.
2. **P**: put words 0 to 1031 in 24 rows of 43 columns. Add 2 parity symbols to each column. The code is (26, 24), and there are 43 columns.
3. **Q**: take 26 diagonals through the 26 rows (P parity included). Each diagonal has 43 symbols. Add 2 parity symbols. The code is (45, 43).

The word of diagonal *n* (0 to 25) at position *m* (0 to 42) is:

```math
(44m + 43n) \bmod 1118
```

Each code word *s* has *N* symbols: 26 for P and 45 for Q. The two parity symbols are the last ones. They make these sums zero:

```math
\sum_{i=0}^{N-1} s_i = 0 \qquad \sum_{i=0}^{N-1} s_i \, \alpha^{N-1-i} = 0
```

A decoder can repeat P and Q in turns until the EDC is correct.

## 5 Scrambler

![The scrambler of a CD-ROM](images/cd-rom-scrambler.svg)

The recorder scrambles bytes 12–2351 of each sector. It does not scramble the sync. The scrambler prevents regular patterns on the disc.

- It is a 15-bit shift register with the polynomial x¹⁵ + x + 1.
- The register starts with the value 1 at each sector.
- Combine the output with the data by exclusive-or, least significant bit first. The first bytes of the sequence are 01h, 80h, 00h, 60h.

The scrambled bytes go to the CIRC encoder as if they were audio. The recorder exchanges the two bytes of each 16-bit word for this step.

An image file usually has the sectors without the scrambling.

## 6 CD-ROM XA sectors

CD-ROM XA uses mode 2. An 8-byte subheader follows the header.

### 6.1 Subheader

| Pos | Field | Contents |
| --- | --- | --- |
| 16, 20 | File number | 0 to 255. Not 0 for an interleaved file |
| 17, 21 | Channel number | 0 to 31 |
| 18, 22 | Submode | See below |
| 19, 23 | Coding information | The format of audio or video |

The second group of 4 bytes is a copy of the first group.

| Submode bit | Name | Meaning of 1 |
| --- | --- | --- |
| 7 | End of file | The last sector of a file |
| 6 | Real time | The player must process the sector in real time |
| 5 | Form | 0 = form 1, 1 = form 2 |
| 4 | Trigger | The application gets a signal |
| 3 | Data | Program data |
| 2 | Audio | ADPCM audio |
| 1 | Video | Video data |
| 0 | End of record | The last sector of a record |

Only one of the bits data, audio and video is 1.

### 6.2 Form 1

| Pos | Len | Field |
| --- | --- | --- |
| 24 | 2048 | User data |
| 2072 | 4 | EDC over bytes 16–2071 |
| 2076 | 172 | P parity |
| 2248 | 104 | Q parity |

For the P and Q parity, use zero for the 4 header bytes. Thus the parity does not change when the sector moves to a different address.

### 6.3 Form 2

| Pos | Len | Field |
| --- | --- | --- |
| 24 | 2324 | User data |
| 2348 | 4 | EDC over bytes 16–2347, or zero |

Form 2 is for audio and video that can accept some errors.

## 7 Tracks and gaps

| Transition | Rule |
| --- | --- |
| Start of the first data track | A pause of 2 s of data sectors is before LSN 0 |
| Audio track to data track | The pre-gap has a first part of 1 s minimum that continues the audio, then a second part of 2 s minimum of data sectors |
| Data track to a data track with a different sector mode | The same pre-gap. The first part has the sector mode of the previous track |
| Data track to audio track | The data track ends with a post-gap of 2 s minimum. Then the audio track starts with its pause |
| Data track to lead-out | The data track ends with a post-gap of 2 s minimum |

- A change of the sector mode also starts a new track.
- The sectors of a gap have no user data. In mode 1 the user bytes are zero.
- The CONTROL field of the Q channel is 0100b or 0110b for a data track.

## 8 XA file system data

CD-ROM XA uses the ISO 9660 file system ([ECMA-119](https://ecma-international.org/publications-and-standards/standards/ecma-119/)) with two additions.

### 8.1 Volume descriptor

The application area of the primary volume descriptor has this label:

| Pos | Len | Contents |
| --- | --- | --- |
| 1024 | 8 | `CD-XA001` |
| 1032 | 2 | Flags, zero |
| 1034 | 8 | The name of a start directory, or zero |
| 1042 | 8 | Zero |

### 8.2 Directory record

The system use area of each directory record has 14 bytes. Numbers have the most significant byte first.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Group number of the owner |
| 2 | 2 | User number of the owner |
| 4 | 2 | Attributes |
| 6 | 2 | `XA` |
| 8 | 1 | File number, the same as in the subheader |
| 9 | 5 | Zero |

| Attribute bit | Meaning |
| --- | --- |
| 0, 2 | The owner can read, can execute |
| 4, 6 | The group can read, can execute |
| 8, 10 | All users can read, can execute |
| 11 | The file has form 1 sectors |
| 12 | The file has form 2 sectors |
| 13 | The file is interleaved |
| 14 | The file is a CD audio track |
| 15 | Directory |

### 8.3 ADPCM audio

| Level | Sample rate | Bits | Stereo: one sector of | Mono: one sector of |
| --- | --- | --- | --- | --- |
| B | 37.8 kHz | 4 | 4 | 8 |
| C | 18.9 kHz | 4 | 8 | 16 |

An audio sector has 18 sound groups of 128 bytes, and then 20 zero bytes. The format of the sound group, the filters and the coding information byte are in [cd-green.md](cd-green.md), section 7. CD-i has one more level, A.

## 9 Sources

- [ECMA-130](https://ecma-international.org/publications-and-standards/standards/ecma-130/), 2nd edition: sectors, EDC, ECC and scrambler. This is a free standard.
- [ISO/IEC 10149](https://archive.org/details/Isoiec10149ed2.0en), 2nd edition: the same contents as ECMA-130.
- [CD-ROM XA](https://archive.org/details/xa-10-may-1991), May 1991, Philips, Sony and Microsoft: subheader, attributes and ADPCM.
- The `dc_fs` and `dc_cd` libraries of DeckCast.
