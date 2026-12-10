# DDP 2.00 compatible fileset for audio CDs

This document is an open description of the fileset that CD replication plants accept as a "DDP image" for Red Book audio CDs. It tells a program how to read and write such a fileset.

This document is not the DDP specification of DCA, Inc. Nobody who wrote it read that specification. DDP® is a trademark of DCA, Inc. In this document, "DDP" refers to the format only.

## 1 Compatibility

This description is compatible with five existing programs:

- A reader that inspects and converts filesets ("the reference reader").
- A writer that makes filesets from CUE sheets ("the reference writer").
- A reader that plays filesets ("the second reader").
- A writer that makes filesets from WAV files ("the second writer").
- A commercial player that plays, checks and burns filesets ("the third reader").

Where the programs do not agree, this document tells a writer what to do so that all of them read the fileset correctly.

Before you send a fileset to a replication plant, compare it with a fileset from a commercial mastering program (see section 10).

## 2 Conventions

- The first position in a record is 0. "n–m" includes positions n and m.
- "Space" is the character 20h.
- A text field contains ASCII characters. Fill the unused positions of a field with spaces.
- A numeric field contains spaces, then digits, with no space after the digits ("right-aligned"). A field that contains only spaces has no value.
- A left-aligned field contains the value, then spaces.
- The records of DDPID, DDPMS and the PQ file have no line ends between them.

## 3 The fileset

A fileset is one directory with these files:

| File | Name | Contents |
| --- | --- | --- |
| Identifier | `DDPID` | One record that identifies the fileset (section 4). |
| Map stream | `DDPMS` | One record for each of the other files: its name and its type (section 5). |
| Subcode descriptor | Any name. The reference writer uses `SD`, the second writer uses `PQDESCR`. Other names in use are `PQDESC`. | The PQ data: tracks, indexes, ISRCs, the UPC/EAN and the flags (section 6). |
| Main data | Any name. Both writers use `IMAGE.DAT`. Some programs use a name from the disc title. | The audio sectors (section 7). |
| CD-TEXT | Any name. Both writers use `CDTEXT.BIN`. Optional. | The CD-TEXT packs (section 8). |
| Checksums | Any name that ends in `.MD5`. The second writer uses `MD5_CHECKSUM.MD5`. Optional. | The MD5 of each other file (section 9). |

A reader opens `DDPID` and `DDPMS` by their names. It finds all other files from the DSI field of the map stream. Remove the spaces at the end of DSI before you use it as a file name. Do not find a file from a fixed name.

## 4 DDPID

`DDPID` contains one record of 128 characters. The file has no other data: the second reader refuses a file of a different length.

### 4.1 Common fields

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 8 | DDPID | The DDP level: `DDP 1.00`, `DDP 1.01`, `DDP 2.00` or `DDP 2.10`. |
| 8 | 13 | UPC | The UPC/EAN of the disc, or spaces. |
| 21 | 8 | MSS | Not known. Both writers write spaces. |
| 29 | 8 | MSL | Not known. Both writers write spaces. |
| 37 | 1 | MED | Not known. Both writers write a space. |
| 38 | 48 | MID | The master identifier, left-aligned. |

### 4.2 Layouts

The DDP level selects the layout of positions 86–127:

| Level | Layout |
| --- | --- |
| `DDP 2.00` | 1 |
| `DDP 2.10` | 2 |
| `DDP 1.00`, `DDP 1.01` and all other values | 0 |

Layout 0:

| Pos | Len | Field |
| --- | --- | --- |
| 86 | 2 | SIZ |
| 88 | 40 | TXT |

Layouts 1 and 2:

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 86 | 1 | BK | Not known. |
| 87 | 2 | TYPE | The media: `CD` for a Red, Yellow or Green Book CD, `O` for an Orange Book (recordable) disc. Other values are DVD. |
| 89 | 1 | NSIDE | DVD only: the number of sides. Write a space for a CD. |
| 90 | 1 | SIDE | DVD only: the side. Write a space for a CD. |
| 91 | 1 | NLAYER | DVD only: the number of layers. Write a space for a CD. |
| 92 | 1 | LAYER | DVD only: the layer. Write a space for a CD. |

When TYPE is `CD`, the reference reader reads SIZ at 93–94 and TXT at 95–127.

When TYPE is not `CD`, the reference reader reads DIR at 93, DSIZE at 94, SSCRST at 95 and SSCRMD at 96. Then layout 1 has SIZ at 97–98 and TXT at 99–127. Layout 2 has CPSRAV at 97, CPS_TY at 98–99 and RMA at 100–101. The reference reader does not read positions 102–127.

> **CAUTION:** For TYPE `CD`, the reference writer writes SIZ at 94–95 and TXT at 96–127, one position later than the reference reader reads them. The second reader reads a text field at 96–127: the name of the program that made the fileset. The second writer writes spaces in 86 and 89–127. The third reader reads SIZ at 93–94. If that is not a SIZ it knows, it reads SIZ at 94–95 and TXT after it. SIZ is the number of characters in TXT, as two digits. Write spaces in positions 93–127. Then all five programs read the record correctly.

## 5 DDPMS (map stream)

`DDPMS` contains map packets. Each packet has 128 characters. A reader stops at the end of the file, or at a packet that is not complete.

### 5.1 Fields

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 4 | MPV | `VVVM`. |
| 4 | 2 | DST | The stream type (section 5.2). |
| 6 | 8 | DSP | Not known. |
| 14 | 8 | DSL | The length of the stream: sectors for `D0`, bytes for `S0`. |
| 22 | 8 | DSS | The first sector of the stream. |
| 30 | 8 | SUB | The sub-type, left-aligned (section 5.2). |
| 38 | 2 | CDM | The CD mode: `DA` for audio. The first main data packet must have `DA`. |
| 40 | 1 | SSM | The source storage mode: how many bytes of each sector are in the file. For CDM `DA`, `0` and `7` both mean 2352 bytes. The third reader refuses other values. The reference writer writes `7` and the second writer writes `0`. |
| 41 | 1 | SCR | Not known. For `D0`, the reference writer writes `1` and the second writer writes `0`. |
| 42 | 4 | PRE1 | Not known. |
| 46 | 4 | PRE2 | The pregap of track 01, in sectors, right-aligned. Example: ` 150`. |
| 50 | 4 | PST | The postgap of the stream, in sectors. Write spaces. |
| 54 | 1 | MED | Not known. |
| 55 | 2 | TRK | The track number. `00` in the CD-TEXT packet: the CD-TEXT is in the lead-in. |
| 57 | 2 | IDX | The index. |
| 59 | 12 | ISRC | An ISRC. |
| 71 | 3 | SIZ | Not known. The reference writer writes ` 17` and the second writer writes `017`. The third reader does not read it. |
| 74 | 17 | DSI | The file name of the stream, left-aligned. |

For layouts 1 and 2, these fields follow: PRE1NXT at 91, PAUSEADD at 92–95, OFS at 96–103, PAD at 104–112 and NEW at 113–127. For layout 0, NEW is at 91–127. The meaning of these fields is not known.

### 5.2 Stream types

| DST | SUB | Stream |
| --- | --- | --- |
| `D0` | Spaces | Main data |
| `S0` | `PQ DESCR` | Subcode descriptor |
| `S0` | `CDTEXT` and two spaces | CD-TEXT |
| `D2` | Any value | Lead-in data. Not used for audio CDs. |
| `D3` | Any value | Lead-out data. Not used for audio CDs. |
| `D4` | Any value | Fill data. Not used for audio CDs. |
| `T0` | Any value | Volume, track and index text. |
| `T1` | Any value | Commentary text, for example a cue sheet of the disc. |
| `T2` | Any value | Customer information, as text. |
| `T3` | Any value | Text in ITTS format. |

Text streams (`T0` to `T3`) do not change the replicated disc. A writer can add a text stream to give notes to the plant or to other programs.

The third reader uses SUB, not DST, to find the type of a `D0` or `S0` stream: 8 spaces is main data. It shows an error for any other SUB that is not in the table. It ignores packets with other DST values.

### 5.3 Rules

- Put one `D0` packet in the map stream. If there are more, the reference reader does not read the audio.
- The sequence of the packets is free. The readers find each stream from its DST and SUB. The two writers use different sequences (section 5.4).
- For the `D0` stream:
  - DSL is more than 0.
  - DSS + DSL is equal to the time of the lead-out packet of the PQ file.
  - DSS + PRE2 is equal to the time of track 01, index 01.
  - If DSS or PRE2 contains only spaces, a reader uses 0.
  - The length of the main data file is DSL × 2352 bytes. If it is not, the third reader shows a warning.
- The third reader shows an error if DSS + DSL of the main data is not equal to the time of the lead-out packet.
- The length of each `S0` file is DSL bytes. If it is not, the third reader shows a warning.

### 5.4 Packets of the reference writer

The reference writer writes the packets in this sequence:

1. `S0` / `CDTEXT`, only if the disc has CD-TEXT. DSI is the file name of the CD-TEXT file, DSL is its length in bytes and TRK is `00`.
2. `S0` / `PQ DESCR`. DSI is the file name of the PQ file and DSL is its length in bytes.
3. `D0`. DSI is the file name of the main data. DSL is the lead-out time in sectors, CDM is `DA`, SSM is `7`, SCR is `1` and PRE2 is the pregap of track 01.

In all packets, DSS is spaces, SIZ is ` 17` and positions 91–127 are spaces.

The second writer writes the packets in this sequence:

1. `D0`. DSI is `IMAGE.DAT`. DSL is the lead-out time in sectors, CDM is `DA`, SSM is `0`, SCR is `0` and PRE2 is the pregap of track 01.
2. `S0` / `PQ DESCR`. DSI is `PQDESCR` and DSL is its length in bytes.
3. `S0` / `CDTEXT`, only if the disc has CD-TEXT. DSI is `CDTEXT.BIN`, DSL is its length in bytes and TRK is `00`.

In all packets, DSS is spaces, SIZ is `017` and positions 91–127 are spaces.

## 6 Subcode descriptor (PQ)

The PQ file contains packets. Each packet has 64 characters. A reader ignores a packet if SPV is not `VVVS`.

### 6.1 Fields

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 4 | SPV | `VVVS`. |
| 4 | 2 | TRK | The track: `00` to `99`, or `AA` for the lead-out. A reader also accepts `A2` for the lead-out, and ignores `A0` and `A1`. |
| 6 | 2 | IDX | The index: `00` to `99`. |
| 8 | 2 | HRS | Hours. The readers do not read it. Both writers write spaces. Write spaces. |
| 10 | 2 | MIN | Minutes: `00` to `89`. |
| 12 | 2 | SEC | Seconds: `00` to `59`. |
| 14 | 2 | FRM | Frames: `00` to `74`. |
| 16 | 2 | C1 | The control flags (section 6.3). |
| 18 | 2 | C2 | Spaces. |
| 20 | 12 | ISRC | The ISRC of the track, or spaces. |
| 32 | 13 | UPC | The UPC/EAN of the disc, or spaces. If the UPC/EAN in the PQ file is not the same as in `DDPID`, the third reader shows a warning. Write the same value in both. |

> **CAUTION:** The UPC/EAN must be in the PQ file. Some programs write it only in `DDPID`. Then the replicated disc can have no UPC/EAN in its subcode.
| 45 | 19 | TXT | Spaces. |

### 6.2 Time

The time of a packet in sectors is (MIN × 60 + SEC) × 75 + FRM. Time 0 is the start of the main data (the start of the pregap of track 01).

### 6.3 Control flags (C1)

C1 has two characters.

The first character is one decimal digit. Its bits are:

| Bit | Value | Flag |
| --- | --- | --- |
| 0 | 1 | Pre-emphasis |
| 1 | 2 | Digital copy permitted |
| 2 | 4 | Data track. Do not set it. The reference reader shows an error. |
| 3 | 8 | Four-channel audio |

The second character is `1`, or `S` for the serial copy management system (SCMS).

The third reader accepts only `0`, `1`, `2` and `3` as the first character, and only `1` and `S` as the second character. It shows an error for other values. If the second character is `S`, it clears "digital copy permitted" for the track and shows a warning.

Thus `01` means: no pre-emphasis, and digital copy not permitted. `21` means: digital copy permitted. The second writer writes `01` in all packets.

Do not set "digital copy permitted" and SCMS together. The reference reader shows an error.

> **CAUTION:** The reference writer writes the first character as a hexadecimal digit. Thus "digital copy permitted" with four-channel audio gives `A` or `B`, and the reference reader shows an error for these values. A writer must not set both flags.

### 6.4 Sequence

Write the packets in this sequence:

1. One lead-in packet: TRK `00`, IDX `00`, time 00:00:00, and the UPC/EAN of the disc. No ISRC.
2. For each track, from track 01: one packet for each index of the track, in index order.
3. One lead-out packet: TRK `AA`, IDX `01` and the total time. No ISRC.

> **NOTE:** Both writers write the lead-out packet two times. All three readers use the first lead-out packet. A writer can write it one time or two times (see section 10).

### 6.5 Rules

The reference reader shows an error if one of these rules is not followed:

- The time of a packet is not less than the time of the packet before it. Two packets can have the same time only if the first packet is the lead-in or an index 00.
- The track number of each track is one more than the track number of the track before it.
- The first index of a track is 00 or 01.
- The index numbers in a track increase.
- Each track has index 01.
- All packets from index 01 of a track have the same C1. If C1 of index 00 is different, the reference reader uses C1 of index 01 for the track.
- A track has a maximum of one ISRC. Put it in the first packet of the track. Some programs write it in all packets of the track: readers accept this.
- The disc has a maximum of one UPC/EAN.
- Track 01, index 00 starts at time 0.
- The pregap of track 01 is a minimum of 150 sectors (2 seconds).
- Each track is a minimum of 300 sectors (4 seconds).
- The disc has a minimum of one track.

The third reader also checks these rules:

- The total time is a maximum of 80 minutes (360 000 sectors).
- The track numbers are 01 to 99.
- Each index has a length of more than 0 sectors.
- CD-TEXT text contains only ISO 8859-1 characters.

### 6.6 ISRC

An ISRC has 12 characters:

- Positions 0–1: letters A–Z.
- Positions 2–4: letters A–Z or digits.
- Positions 5–11: digits.

### 6.7 UPC/EAN

A UPC/EAN has 13 digits. Position 12 is the check digit. To calculate it, do these steps:

1. Multiply the digits at the even positions 0–10 by 1.
2. Multiply the digits at the odd positions 1–11 by 3.
3. Add all the results.
4. The check digit is (10 − (sum mod 10)) mod 10.

If the check digit is not correct, the reference reader shows a warning, and then uses the value.

## 7 Main data

The main data contains audio sectors of 2352 bytes. Each sector contains 588 stereo samples: 44.1 kHz, 16 bits, two channels, interleaved.

The byte order is little-endian: the low byte of each sample is first. All four programs use little-endian, and the documentation of the reference writer says so. The second reader also decodes a fileset from a commercial mastering program correctly as little-endian. Some descriptions of the format say big-endian, but the programs in use do not write it.

The length of the main data is a whole number of sectors. If the audio does not fill the last sector, fill it with zeros.

Sector s starts at byte (s − DSS) × 2352 in the file. Sector s is in the range DSS to DSS + DSL − 1.

## 8 CD-TEXT

The CD-TEXT file contains the CD-TEXT packs of the lead-in, with no header. Each pack has 18 bytes. A reader stops at the end of the file. A reader also stops at a last single byte of 00h.

| Byte | Bits | Contents |
| --- | --- | --- |
| 0 | 7–0 | Pack type |
| 1 | 7 | Extension flag |
| 1 | 6–0 | Track number |
| 2 | 7–0 | Sequence number |
| 3 | 7 | Double-byte characters |
| 3 | 6–4 | Block number |
| 3 | 3–0 | Character position |
| 4–15 | | Text: 12 bytes |
| 16–17 | | CRC, high byte first |

Pack types:

| Code | Type | Code | Type |
| --- | --- | --- | --- |
| 80h | Title | 88h | TOC |
| 81h | Performer | 89h | TOC 2 |
| 82h | Songwriter | 8Ah–8Ch | Reserved |
| 83h | Composer | 8Dh | Closed information |
| 84h | Arranger | 8Eh | UPC/EAN (track 0) or ISRC |
| 85h | Message | 8Fh | Size information |
| 86h | Disc ID | | |
| 87h | Genre | | |

To calculate the CRC, do these steps:

1. Calculate CRC-16 on bytes 0–15, with the polynomial 1021h, high bit first, from the start value 0000h.
2. Invert all bits of the result.
3. Write the result in bytes 16–17.

This is the same pack layout and CRC as the CD-TEXT in the lead-in of a disc (see `docs/modules/cd.md`).

### 8.1 Text packs

- The character code 00h is ISO 8859-1: one byte for each character.
- For each pack type, join the texts in this sequence: the disc, then track 1, track 2, and so on. Put the byte 00h after each text. Then cut the result into packs of 12 bytes. Fill the last pack with 00h.
- The track number of a pack is the text of its first byte: 0 for the disc, n for track n.
- The character position is the position of the first byte of the pack in its text: 0 to 14, or 15 for 15 and more.
- The sequence numbers start at 0 and increase by 1 for each pack in a block, through all pack types. The size information packs are the last packs of the block.
- Write a pack type only if one of its texts is not empty.

### 8.2 Genre (87h)

The genre is for the disc only. Its data is a genre code of 2 bytes (high byte first), then a text in ISO 8859-1, then 00h. Code 0 is "not used" and code 1 is "not defined".

### 8.3 Size information (8Fh)

Each block has three size information packs, with track numbers 0, 1 and 2. Join their text bytes in that sequence to get 36 bytes:

| Byte | Contents |
| --- | --- |
| 0 | Character code. 00h is ISO 8859-1. |
| 1 | First track number. |
| 2 | Last track number. |
| 3 | Copy flags. 00h for none. |
| 4–19 | The number of packs of each pack type, 80h to 8Fh. The count for 8Fh is 3. |
| 20–27 | The last sequence number of each block, 0 to 7. |
| 28–35 | The language code of each block, 0 to 7. 09h is English and 0Fh is French. |

## 9 Checksum files

A fileset can contain checksum files. They are not in the map stream and do not change the replicated disc. Readers search the fileset directory for small files that are not streams of the map stream, and read each one as a checksum file.

### 9.1 MD5 file

The name extension is `.MD5`. Known names are `CHECKSUM.MD5`, `MD5_CHECKSUM.MD5` and `MD5-Checksum.md5`.

The MD5 file contains one line for each other file of the fileset, in ASCII:

- 32 hexadecimal digits of the MD5 of the file, in lower case.
- Two spaces. A reader also accepts one space and `*`, or one space and `-`. The reference writer writes one space and `*`.
- The file name, as in DSI. The reference reader accepts a maximum of 16 characters.
- CR LF. Readers also accept LF.

A reader ignores empty lines, and lines that start with `#` or `;`.

A file that contains only one line with only 32 hexadecimal digits is also an MD5 file: the MD5 of the main data. Some programs add more files to the fileset, for example a text file. If such a file is in the checksum file, a reader also checks it.

The third reader also accepts these variants. A writer does not use them:

- File name extensions `.txt` and `.chk` when the user opens the file.
- ` -` or `=` between the two parts of a line.
- Lines that start with `[` or `#`, and lines that contain `version`. The reader ignores them.
- 8 hexadecimal digits in place of 32: a CRC-32 in place of an MD5.

### 9.2 CRC-32 file

The name is `CHECKSUM.TXT`. The file has the format of an INI file, in ASCII:

```
[CRC32 Checksum]
IMAGE.DAT=0123ABCD
```

- The first line is `[CRC32 Checksum]`.
- Then one line for each other file of the fileset: the file name as in DSI, `=`, and the CRC-32 of the file as 8 hexadecimal digits in upper case.
- A reader ignores lines that start with `;`.

The CRC-32 is the CRC-32 of ISO-HDLC (the same as in ZIP and PNG).

## 10 Open questions

Answer these questions with filesets from other mastering programs before a writer is used for replication:

1. **DDPID, TYPE `CD`:** are SIZ and TXT at 93–127 (as the reference reader reads) or at 94–127 (as the reference writer writes)? The second reader reads TXT at 96–127, and the third reader accepts both positions. Until then, write spaces in 93–127.
2. **Fields with no known meaning:** MSS, MSL, MED, BK, DSP, PRE1, SCR, SIZ, PRE1NXT, PAUSEADD, OFS, PAD and NEW. The two writers write different values in SCR and SIZ (section 5.4). A writer uses the values of one writer in section 5.4, and spaces.
3. **Lead-out packet:** both writers write it two times, and all three readers use the first. Find out whether replication plants expect one or two packets.
4. **Checksum formats of other programs:** the reference reader also reads the checksum files of several commercial mastering programs. Their formats are not described here, but section 9 covers the files that a writer makes.
