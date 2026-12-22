# Green: CD-i

This document describes CD-i (Compact Disc Interactive): the disc layout, the sectors, the file system, the ADPCM audio and the picture formats.

DeckCast wrote this document. It is not the Green Book of Philips and Sony. The sources are in section 9. The document does not describe the player hardware or the CD-RTOS operating system.

## 1 Conventions

- A *sector* is the physical unit of 2352 bytes. A *block* is the data of one sector for the file system: 2048 bytes in form 1.
- Block 0 has the absolute time 00:02:00. Block *b* thus has the absolute time *b* + 150 frames.
- All numbers have the most significant byte first. This is the byte order of the 68000 processor.
- Text fields have spaces at the end, unless this document says something different.
- A date in the disc label has 16 digits: `YYYYMMDDHHMMSStt`. "tt" is 1/100 s. All zeros = not used.
- A date in a directory has 6 binary bytes: year − 1900, month, day, hour, minute, second.

## 2 Disc and tracks

### 2.1 Tracks

- Track 1 is a CD-i track. It has the disc label, and it holds all the CD-i data in most titles. Audio tracks can follow.
- A track is a minimum of 300 sectors long, without its pause.
- The TOC does not show the CD-i tracks. The first track number in TOC item A0h is the number of CD-i tracks plus 1. The disc type is 10h.
- The lead-in is a mode 2 data track. The lead-out has the type of the last track.

### 2.2 Track 1

![Track 1 of a CD-i disc](images/cd-i-track.svg)

| Blocks | Contents |
| --- | --- |
| −150 to 15 | 166 message sectors |
| 16 and more | Disc label, form 1 |
| After the label | A minimum of 2250 message sectors (30 s) |
| Then | Path table, directories, files and empty sectors |

If audio tracks follow, a minimum of 2250 message sectors are immediately before the first audio track.

An image in BIN and CUE format starts at block 0. The recorder makes the 150 sectors of the pause.

## 3 Sectors

### 3.1 Forms

CD-i uses mode 2 sectors with an 8-byte subheader. The forms 1 and 2, the EDC and the parity are the same as for CD-ROM XA: see [cd-yellow.md](cd-yellow.md), section 6.

### 3.2 Subheader rules

- All sectors of a file have the same file number. File number 0 is only for a file without interleaving.
- Data and video use channels 0 to 31. Audio uses channels 0 to 15. A real-time record can thus have 32 channels.
- A player selects channels with a 32-bit mask.

| Contents | Form 1 | Form 1, real time | Form 2 | Form 2, real time |
| --- | --- | --- | --- | --- |
| Audio | No | No | Yes | Yes |
| Video | Yes | No | Yes | Yes |
| Data | Yes | Yes | No | No |
| Empty | Yes | Yes | Yes | Yes |
| Message | No | No | Yes | No |

### 3.3 Empty and message sectors

- *Empty sector*: channel 0, coding information 0, and the bits data, audio and video are 0. Form 2 with zero data is recommended.
- *Message sector*: form 2, submode 20h, all other subheader bytes 0. The data makes a spoken warning when an audio player plays the scrambled sector.

## 4 Disc label

The label starts at block 16. It has one or more file structure volume descriptors, and then a terminator. Each one has one block.

### 4.1 Volume descriptor

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Type: 1 = standard, 2 = a coded character set |
| 1 | 5 | `CD-I ` (with a space at the end) |
| 6 | 1 | Version: 1 |
| 7 | 1 | Flags. Bit 0 = 1: the escape sequence is not registered in ISO 2375 |
| 8 | 32 | System identifier: `CD-RTOS` |
| 40 | 32 | Disc name |
| 84 | 4 | The number of blocks in the volume |
| 88 | 32 | The escape sequence of the character set, or 0 |
| 122 | 2 | The number of discs in the album |
| 126 | 2 | The number of this disc |
| 130 | 2 | Block size: 2048 |
| 136 | 4 | The length of the path table in bytes |
| 148 | 4 | The block of the path table |
| 190 | 128 | Album |
| 318 | 128 | Publisher |
| 446 | 128 | Data preparer |
| 574 | 128 | Application: the path of the program that the player starts |
| 702 | 32 | Copyright file |
| 739 | 32 | Abstract file |
| 776 | 32 | Bibliography file |
| 813 | 16 | Creation date |
| 830 | 16 | Modification date |
| 847 | 16 | Expiration date |
| 864 | 16 | Effective date |
| 881 | 1 | Structure version: 1 |
| 883 | 512 | For the application |

All positions that are not in the table are zero.

### 4.2 Terminator

The terminator has the type 255, `CD-I ` and the version 1. The remaining bytes are zero.

### 4.3 Subheaders

The label sectors have file 0, channel 0 and submode 09h. The last sector has submode 89h.

## 5 File system

### 5.1 File names

- A name has a maximum of 28 characters: letters, digits, `_`, `.` and `$`. A minimum of one character is a letter or a digit.
- Upper-case and lower-case letters stay as they are.

### 5.2 Path table

The path table has one entry for each directory. Directories with a lower level come first. Directories with the same parent are in the order of their names.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Name length *n* |
| 1 | 1 | Length of the extended attribute record |
| 2 | 4 | The block of the directory |
| 6 | 2 | The entry number of the parent, from 1 |
| 8 | *n* | The name, and a zero byte if *n* is odd |

The first entry is the root. Its name is one zero byte, and its parent is 1.

### 5.3 Directory

- A directory is a file of records. A record does not cross the end of a block.
- The first record is the directory. The second record is the parent.
- The name of the first record is 00h, and the name of the second record is 01h. On a real disc, the second record of the root also had 00h. A reader must accept both values.
- A reader must not use the order of the other records.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Record length |
| 1 | 1 | Length of the extended attribute record |
| 2 | 4 | 0 |
| 6 | 4 | The first block of the file |
| 10 | 4 | 0 |
| 14 | 4 | File size in bytes. A form 2 sector counts as 2048 bytes |
| 18 | 6 | Creation date |
| 24 | 1 | 0 |
| 25 | 1 | Flags. Bit 0 = hidden |
| 26 | 2 | Interleave: two bytes *a* and *b*, or 0 |
| 28 | 2 | 0 |
| 30 | 2 | The number of the disc in the album. 0 = this disc |
| 32 | 1 | Name length *n* |
| 33 | *n* | Name, and a zero byte if *n* is even |
| 33 + *n* (+ 1) | 4 | Owner: group, then user |
| + 4 | 2 | Attributes |
| + 6 | 2 | 0 |
| + 8 | 1 | File number of the subheaders |
| + 9 | 1 | 0 |

- An interleave of *a*:*b* means *a* sectors of the file, then *b* sectors of other files, again and again.
- The attribute bits are the same as for CD-ROM XA, but bits 11 to 13 are reserved.
- Directory and path table sectors have submode 08h. The last sector has submode 89h.

### 5.4 Standard files

The root directory can have these files: `path_tbl` (the path table), `album`, `author` and `manufacturer`. The programs are usually in the directory `CMDS`.

## 6 Real-time files

- A real-time file has real-time records. A record has audio, video and data sectors that the player must read at the speed of the disc. The last sector of a record has the end-of-record bit.
- The audio is the clock. The video and the data must agree with it.
- Put important data in form 1 sectors before the real-time record. The player can then read them again after an error.
- A program file has form 1 sectors with the data bit and without the real-time bit.

## 7 ADPCM audio

### 7.1 Levels

| Level | Sample rate | Bits | Stereo: one sector of | Mono: one sector of |
| --- | --- | --- | --- | --- |
| A | 37.8 kHz | 8 | 2 | 4 |
| B | 37.8 kHz | 4 | 4 | 8 |
| C | 18.9 kHz | 4 | 8 | 16 |

| Coding information bits | Contents |
| --- | --- |
| 7 | 0 |
| 6 | 1 = emphasis |
| 5 and 4 | 0 = 4 bits, 1 = 8 bits |
| 3 and 2 | 0 = 37.8 kHz, 1 = 18.9 kHz |
| 1 and 0 | 0 = mono, 1 = stereo |

### 7.2 Sound group

A sector has 18 sound groups of 128 bytes and then 20 zero bytes. A sound group has 16 parameter bytes and 112 sample bytes. It is divided into *sound units* of 28 samples. A parameter byte has the filter in bits 7 to 4 and the range in bits 3 to 0.

**Level A** has 4 units.

- Parameter byte *i* is for unit *i* mod 4. Each parameter is thus there four times.
- Sample *k* of unit *j* is in byte 16 + *j* + 4 × *k*.

**Levels B and C** have 8 units.

- Parameter bytes 0 to 3 are for units 0 to 3. Bytes 4 to 7 are a copy. Bytes 8 to 11 are for units 4 to 7. Bytes 12 to 15 are a copy.
- Byte 16 + *l* + 4 × *k* has sample *k* of unit 2 × *l* in bits 3 to 0, and of unit 2 × *l* + 1 in bits 7 to 4.

In mono, the units follow each other. In stereo, the even units are the left channel and the odd units are the right channel.

A sector thus has 2016 samples at level A and 4032 samples at levels B and C. In stereo, each channel has half of them.

### 7.3 Decoder

```math
y_n = d \times 2^{S - \mathrm{range}} + K_0 \, y_{n-1} + K_1 \, y_{n-2}
```

- *d* is the sample as a two's complement number. *S* is 8 for level A and 12 for levels B and C.
- Limit the result to 16 bits.
- The range is 0 to 8 for level A and 0 to 12 for levels B and C.

| Filter | K0 | K1 |
| --- | --- | --- |
| 0 | 0 | 0 |
| 1 | 0.9375 | 0 |
| 2 | 1.796875 | −0.8125 |
| 3 | 1.53125 | −0.859375 |

The sources do not give the rounding of the prediction.

## 8 Pictures

### 8.1 Coding information

| Bits | Contents |
| --- | --- |
| 7 | 1 = the application defines the format |
| 6 | 1 = the sector has odd lines |
| 5 and 4 | Resolution: 0 = normal, 1 = double, 3 = high |
| 3 to 0 | 0 = CLUT4, 1 = CLUT7, 2 = CLUT8, 3 = RL3, 4 = RL7, 5 = DYUV, 6 = RGB555 lower, 7 = RGB555 upper, 8 = QHY |

Each picture starts at the start of a sector.

### 8.2 Sizes

| Display | Normal | Double | High |
| --- | --- | --- | --- |
| 625 lines, or discs for all displays | 384 × 280 | 768 × 280 | 768 × 560 |
| 525 lines | 360 × 240 | 720 × 240 | 720 × 480 |

### 8.3 DYUV

- Y has one sample for each pixel. U and V have one sample for each pair of pixels.
- Each value is a difference from the previous value on the line. The application gives the start value of each line to the player.

| Code | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Difference | 0 | 1 | 4 | 9 | 16 | 27 | 44 | 79 | 128 | 177 | 212 | 229 | 240 | 247 | 252 | 255 |

Add the difference modulo 256.

- A pair of pixels has two bytes. Byte 1 has the U code (bits 7 to 4) and the first Y code. Byte 2 has the V code (bits 7 to 4) and the second Y code.
- To make DYUV from R, G and B (0 to 1):

  ```math
  \begin{bmatrix} Y \\ U \\ V \end{bmatrix} =
  \begin{bmatrix} 65.5 & 128.5 & 25.0 \\ -37.8 & -74.2 & 112.0 \\ 112.0 & -93.8 & -18.2 \end{bmatrix}
  \begin{bmatrix} R \\ G \\ B \end{bmatrix} +
  \begin{bmatrix} 16 \\ 128 \\ 128 \end{bmatrix}
  ```

- To make RGB from DYUV:

  ```math
  \begin{aligned}
  R &= Y + 1.371 \, (V - 128) \\
  B &= Y + 1.733 \, (U - 128) \\
  G &= \frac{Y - 0.299 \, R - 0.114 \, B}{0.587}
  \end{aligned}
  ```

### 8.4 Colour table pictures

- CLUT8 and CLUT7 have one byte for each pixel. Bit 7 is 0 in CLUT7.
- CLUT4 has one byte for two pixels. The first pixel is in bits 7 to 4.
- The colour table is application data.

### 8.5 Run-length pictures

- **RL7**: a byte with bit 7 = 0 is one pixel. A byte with bit 7 = 1 starts a run, and the next byte is the length: 2 to 255 pixels. The length 0 means "to the end of the line". The length 1 is not permitted.
- **RL3**: the same, but each byte has two pixels in bits 6 to 4 and bits 2 to 0. The length counts pairs of pixels.
- Each line ends with a run of length 0.

### 8.6 RGB555

The upper byte is in one plane, and the lower byte is in the other plane.

| Bits | Upper byte | Lower byte |
| --- | --- | --- |
| 7 | Transparency | Green, bit 2 |
| 6 and 5 | Red, bits 4 and 3 | Green, bits 1 and 0 |
| 4 to 2 | Red, bits 2 to 0 | Blue, bits 4 to 2 |
| 1 and 0 | Green, bits 4 and 3 | Blue, bits 1 and 0 |

## 9 Sources

- [CD-i Full Functional Specification](https://archive.org/details/cdi_may94_r2_201810), May 1994, Philips and Sony.
- [CD-i Bridge 1.0](https://archive.org/details/cd-i-bridge-specification): discs with a CD-i program that are also CD-ROM XA discs.
- [ECMA-130](https://ecma-international.org/publications-and-standards/standards/ecma-130/): the EDC and the parity.
- DeckCast's own analysis of a commercial disc.
