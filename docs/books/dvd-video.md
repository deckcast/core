# DVD-Video

This document describes a DVD-Video disc: the files, the navigation tables, the video stream, the menus and the commands.

DeckCast wrote this document. It is not the DVD-Video book of the DVD Forum, and we did not read that book. The sources are open descriptions from the analysis of discs, a technical guide of Pioneer, and our own code: see section 10.

## 1 Conventions

- Positions are hexadecimal, from 0. Numbers have the most significant byte first.
- A sector has 2048 bytes.
- An *end address* is the position of the last byte of a table, from the start of the table.
- A *time* has four BCD bytes: hours, minutes, seconds, frames. Bits 7 and 6 of the last byte give the frame rate: 1 = 25 frames/s, 3 = 29.97 frames/s.
- A *PTM* is a 32-bit time of the 90 kHz clock.
- "Reserved" bytes are zero.
- This document only names the fields for region and analogue copy protection. It does not describe encryption.

## 2 Structure

![From the disc to a pack](images/dvd-video-structure.svg)

### 2.1 Files

All files are in the folder `VIDEO_TS`. An `AUDIO_TS` folder can exist and can be empty.

| File | Contents |
| --- | --- |
| `VIDEO_TS.IFO` | Video manager (VMG): the tables of the disc |
| `VIDEO_TS.VOB` | Menus of the disc. Optional |
| `VIDEO_TS.BUP` | Copy of `VIDEO_TS.IFO` |
| `VTS_nn_0.IFO` | Video title set (VTS) *nn*: its tables |
| `VTS_nn_0.VOB` | Menus of the title set. Optional |
| `VTS_nn_1.VOB` to `VTS_nn_9.VOB` | Video of the titles |
| `VTS_nn_0.BUP` | Copy of `VTS_nn_0.IFO` |

- *nn* is 01 to 99.
- The files are on the disc in this order, one after the other.
- The title VOB files are one stream. The split is at a maximum of 524 287 sectors, and it can be at any sector.

### 2.2 Logical parts

| Part | Meaning |
| --- | --- |
| Title | What the user selects, for example a film. A maximum of 99 on a disc |
| Chapter (PTT) | A position in a title |
| Program chain (PGC) | A list of cells with commands before and after them |
| Program (PG) | A group of cells in a PGC |
| Cell | A part of the video. The smallest part that a PGC can play |
| VOB | One or more cells with one continuous clock |
| VOBU | A part of a cell, approximately 0.4 s to 1 s. It starts with a navigation pack |
| Pack | One sector of the stream |

### 2.3 Domains

| Domain | Contents |
| --- | --- |
| First play (FP) | One PGC that runs when the disc starts |
| VMGM | Menus of the disc |
| VTSM | Menus of a title set |
| VTS title | Titles |

## 3 IFO files

### 3.1 First sector

| Pos | Len | `VIDEO_TS.IFO` | `VTS_nn_0.IFO` |
| --- | --- | --- | --- |
| 000 | 12 | `DVDVIDEO-VMG` | `DVDVIDEO-VTS` |
| 00C | 4 | Last sector of the VMG | Last sector of the VTS |
| 01C | 4 | Last sector of the IFO file | the same |
| 020 | 2 | Version: 0011h for version 1.1 | the same |
| 022 | 4 | Category. Byte 1: the regions that are not permitted | Category: 0, or 1 = karaoke |
| 026 | 2 | The number of discs | – |
| 028 | 2 | The number of this disc | – |
| 02A | 1 | Disc side | – |
| 03E | 2 | The number of title sets | – |
| 040 | 32 | Provider name | – |
| 080 | 4 | End address of this table | the same |
| 084 | 4 | Position of the first play PGC, in bytes | – |
| 0C0 | 4 | Menu VOB | Menu VOB |
| 0C4 | 4 | Title table | Title VOB |
| 0C8 | 4 | Menu PGCs | Chapter table |
| 0CC | 4 | Parental control | Title PGCs |
| 0D0 | 4 | Attributes of the title sets | Menu PGCs |
| 0D4 | 4 | Text data | Time maps |
| 0D8 | 4 | Menu cell addresses | Menu cell addresses |
| 0DC | 4 | Menu VOBU addresses | Menu VOBU addresses |
| 0E0 | 4 | – | Title cell addresses |
| 0E4 | 4 | – | Title VOBU addresses |
| 100 | 2 | Menu: video attributes | the same |
| 102 | 2 | Menu: number of audio streams, 0 or 1 | the same |
| 104 | 8 | Menu: audio attributes | the same |
| 154 | 2 | Menu: number of sub-picture streams, 0 or 1 | the same |
| 156 | 6 | Menu: sub-picture attributes | the same |
| 200 | 2 | – | Title: video attributes |
| 202 | 2 | – | Title: number of audio streams, 0 to 8 |
| 204 | 8 × 8 | – | Title: audio attributes |
| 254 | 2 | – | Title: number of sub-picture streams, 0 to 32 |
| 256 | 32 × 6 | – | Title: sub-picture attributes |
| 318 | 8 × 24 | – | Title: karaoke channels |

The positions 0C0 to 0E7 are sector numbers from the start of the IFO file. 0 = no table.

### 3.2 Attributes

**Video, 2 bytes:**

| Byte | Bits | Contents |
| --- | --- | --- |
| 0 | 7 and 6 | 0 = MPEG-1, 1 = MPEG-2 |
| 0 | 5 and 4 | 0 = NTSC, 1 = PAL |
| 0 | 3 and 2 | 0 = 4:3, 3 = 16:9 |
| 0 | 1 | 1 = do not use pan and scan |
| 0 | 0 | 1 = do not use letterbox |
| 1 | 7 and 6 | Closed captions in field 1 and field 2 (NTSC) |
| 1 | 5 to 3 | Picture size: 0 = 720 × 480, 1 = 704 × 480, 2 = 352 × 480, 3 = 352 × 240. PAL: 576 and 288 lines |
| 1 | 2 | 1 = the 4:3 picture has black bars |
| 1 | 0 | 1 = film (PAL) |

**Audio, 8 bytes:**

| Byte | Bits | Contents |
| --- | --- | --- |
| 0 | 7 to 5 | 0 = AC-3, 2 = MPEG-1, 3 = MPEG-2, 4 = LPCM, 6 = DTS |
| 0 | 4 | 1 = karaoke channel data exists |
| 0 | 3 and 2 | 1 = bytes 2 and 3 have the language |
| 0 | 1 and 0 | 0 = no mode, 1 = karaoke, 2 = surround |
| 1 | 7 and 6 | LPCM: 0 = 16, 1 = 20, 2 = 24 bits. MPEG: 3 = with dynamic range control |
| 1 | 5 and 4 | 0 = 48 kHz, 1 = 96 kHz |
| 1 | 2 to 0 | The number of channels − 1 |
| 2 and 3 | | Language: two letters of ISO 639 |
| 5 | | 1 = normal, 2 = for persons with low vision, 3 and 4 = comments of the director |
| 7 | | Data for the mode |

**Sub-picture, 6 bytes:** byte 0: bits 7 to 5 = 0 (run-length code), bits 1 and 0 = 1 if bytes 2 and 3 have the language. Byte 5 is the type: see register 19 in section 8.2.

### 3.3 Title table (VMG)

The table starts with the number of titles (2 bytes), 2 reserved bytes and the end address (4 bytes). An entry has 12 bytes:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Title type: which commands exist, and if the title is one simple PGC |
| 1 | 1 | The number of angles |
| 2 | 2 | The number of chapters |
| 4 | 2 | Parental control mask |
| 6 | 1 | Title set |
| 7 | 1 | The number of the title in the title set |
| 8 | 4 | The first sector of the title set on the disc, from `VIDEO_TS.IFO` |

### 3.4 Chapter table (VTS)

The number of titles (2), reserved (2), end address (4), and then a position (4) for each title. At that position there is an entry of 4 bytes for each chapter: PGC number (2) and program number (2).

### 3.5 PGC lists

**Title PGCs:** the number of PGCs (2), reserved (2), end address (4), and then an entry of 8 bytes for each PGC:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Bit 7 = first PGC of a title. Bits 6 to 0 = title number |
| 1 | 1 | Reserved |
| 2 | 2 | Parental control mask |
| 4 | 4 | Position of the PGC from the start of the list |

**Menu PGCs:** the first level is a list of languages. It has the same header, and then for each language:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Language |
| 2 | 1 | Reserved |
| 3 | 1 | The menus that exist: 80h = title (VMG) or root (VTS), 40h = sub-picture, 20h = audio, 10h = angle, 08h = chapter |
| 4 | 4 | Position of the PGC list of this language |

The PGC list of a language has the same structure as for titles, but bits 3 to 0 of byte 0 give the menu type: 2 = title, 3 = root, 4 = sub-picture, 5 = audio, 6 = angle, 7 = chapter.

### 3.6 Cell and VOBU addresses

**Cell addresses:** the number of VOBs (2), reserved (2), end address (4), and then 12 bytes for each cell: VOB number (2), cell number (1), reserved (1), first sector (4), last sector (4).

**VOBU addresses:** end address (4), and then the first sector (4) of each VOBU.

The sectors are from the start of the menu VOB or the title VOB.

### 3.7 Time maps (VTS)

The number of PGCs (2), reserved (2), end address (4), and then a position (4) for each PGC. A map has the time step in seconds (1), a reserved byte, the number of entries (2, maximum 2048), and the entries (4 bytes each).

An entry gives the sector of the VOBU that plays at that time. Bit 31 = 1 if the next entry is in a different cell. Each PGC must have a map, but it can be empty.

### 3.8 Attributes of the title sets (VMG)

The number of title sets (2), reserved (2), end address (4), and then a position (4) for each title set. A part has its end address (4), the category (4), and a copy of the attributes from position 100 of the VTS file.

### 3.9 Parental control (VMG)

For each country, the table has 8 levels, from 8 to 1. A level has a mask of 16 bits for the VMG and for each title set. A PGC or title can play only if its mask has a bit in common with the mask of the current level.

## 4 Program chain

### 4.1 Header

| Pos | Len | Contents |
| --- | --- | --- |
| 000 | 2 | Reserved |
| 002 | 1 | The number of programs |
| 003 | 1 | The number of cells |
| 004 | 4 | Play time |
| 008 | 4 | User operations that are not permitted (section 7) |
| 00C | 8 × 2 | Audio streams. Bit 15 = available, bits 10 to 8 = stream number |
| 01C | 32 × 4 | Sub-picture streams. Bit 31 = available. The four bytes give the stream for 4:3, wide, letterbox, and pan and scan |
| 09C | 2 | Next PGC |
| 09E | 2 | Previous PGC |
| 0A0 | 2 | "Go up" PGC |
| 0A2 | 1 | Play mode: 0 = in sequence. If not: bit 7 = shuffle (0 = random), bits 6 to 0 = the number of programs − 1 |
| 0A3 | 1 | Still time in seconds at the end. 255 = no limit |
| 0A4 | 16 × 4 | Colours: 0, Y, Cr, Cb |
| 0E4 | 2 | Position of the commands |
| 0E6 | 2 | Position of the program map |
| 0E8 | 2 | Position of the cell list |
| 0EA | 2 | Position of the cell numbers |

The last four values are positions from the start of the PGC. 0 = the part does not exist.

### 4.2 Parts

**Commands:** the number of pre commands (2), post commands (2) and cell commands (2), the end address (2), and then the commands of 8 bytes each in this order. A PGC has a maximum of 128 commands.

**Program map:** one byte for each program: the number of its first cell. The length is even.

**Cell list:** 24 bytes for each cell:

| Pos | Len | Contents |
| --- | --- | --- |
| 00 | 1 | Bits 7 and 6: angle block: 0 = no, 1 = first, 2 = middle, 3 = last. Bits 5 and 4: 1 = angle cell. Bit 3: seamless start. Bit 2: interleaved. Bit 1: the clock starts again. Bit 0: seamless angle |
| 01 | 1 | Bit 6: still after each VOBU. Bit 5: no fast play. Bits 4 to 0: karaoke type |
| 02 | 1 | Still time in seconds after the cell. 255 = no limit |
| 03 | 1 | The cell command, 0 = none |
| 04 | 4 | Play time |
| 08 | 4 | First sector |
| 0C | 4 | End of the first interleaved unit, or 0 |
| 10 | 4 | First sector of the last VOBU |
| 14 | 4 | Last sector |

**Cell numbers:** 4 bytes for each cell: VOB number (2), reserved (1), cell number (1).

### 4.3 How a PGC plays

![How a program chain plays](images/dvd-video-pgc.svg)

1. Do the pre commands.
2. Play the cells. After each cell, wait for its still time and then do its cell command.
3. Wait for the still time of the PGC.
4. Do the post commands.
5. Go to the next PGC. If there is no next PGC, stop.

A link or a jump command stops this sequence.

## 5 Stream

### 5.1 Packs

A VOB file is an MPEG-2 program stream. Each sector is one pack. A pack has one type of data, and padding if necessary.

| Stream | Data |
| --- | --- |
| E0h | Video |
| C0h to C7h | MPEG audio |
| BDh | Private stream 1: the first byte gives the type |
| BFh | Private stream 2: navigation |
| BEh | Padding |

| First byte in stream BDh | Data |
| --- | --- |
| 20h to 3Fh | Sub-picture 0 to 31 |
| 80h to 87h | AC-3 0 to 7 |
| 88h to 8Fh | DTS 0 to 7 |
| A0h to A7h | LPCM 0 to 7 |

### 5.2 Video

| Property | MPEG-2 | MPEG-1 |
| --- | --- | --- |
| Maximum rate | 9.8 Mbit/s | 1.856 Mbit/s |
| Picture, NTSC | 720, 704 or 352 × 480, or 352 × 240 | 352 × 240 |
| Picture, PAL | 720, 704 or 352 × 576, or 352 × 288 | 352 × 288 |
| Maximum group of pictures | 36 fields (NTSC), 30 fields (PAL) | 18 frames, 15 frames |

- The frame rate is 29.97 frames/s for NTSC and 25 frames/s for PAL. A film at 24 frames/s can use the repeat flags of MPEG-2 (NTSC).
- A 16:9 picture must have 720 or 704 columns.
- The maximum rate of the full stream is 10.08 Mbit/s.

### 5.3 Audio

After the first byte, each audio packet in stream BDh has:

| Len | Contents |
| --- | --- |
| 1 | The number of audio frames that start in this packet |
| 2 | Position of the frame for the presentation time. 1 = the byte after this field. 0 = no frame |

LPCM has three more bytes:

| Byte | Bits | Contents |
| --- | --- | --- |
| 0 | 7 | Emphasis |
| 0 | 6 | Mute |
| 0 | 4 to 0 | Number of the first frame, 0 to 19 |
| 1 | 7 and 6 | 0 = 16, 1 = 20, 2 = 24 bits |
| 1 | 5 and 4 | 0 = 48 kHz, 1 = 96 kHz |
| 1 | 2 to 0 | The number of channels − 1 |
| 2 | | Dynamic range. 80h = no change |

| Audio | Frame length | Maximum rate of a stream |
| --- | --- | --- |
| LPCM | 1/600 s: 80 samples at 48 kHz | 6.144 Mbit/s |
| AC-3 | 32 ms | 448 kbit/s |
| MPEG | 24 ms | 912 kbit/s |
| DTS | 10.67 ms | – |

### 5.4 Navigation pack

![A navigation pack: 2048 bytes](images/dvd-video-nav-pack.svg)

Each VOBU starts with a navigation pack. It has a system header and two packets of stream BFh.

| Position in the sector | Contents |
| --- | --- |
| 000 | Pack header |
| 00E | System header |
| 026 | Packet header, length 3D4h, type 00: presentation control information (PCI) |
| 02D | PCI data |
| 400 | Packet header, length 3FAh, type 01: data search information (DSI) |
| 407 | DSI data |

A player has a memory between the disc and the decoders, the *track buffer*. Thus it reads a sector some time before it shows the picture. The DSI is for the disc side: the player uses it before the data goes into the buffer. The PCI is for the display side: the player uses it when the data comes out of the buffer.

**PCI** (positions from 02D):

| Pos | Len | Contents |
| --- | --- | --- |
| 000 | 4 | The sector of this pack |
| 004 | 2 | Flags, for example for analogue protection |
| 008 | 4 | User operations that are not permitted |
| 00C | 4 | Start PTM |
| 010 | 4 | End PTM |
| 014 | 4 | End PTM if the video stops here, or 0 |
| 018 | 4 | Time from the start of the cell |
| 01C | 32 | ISRC |
| 03C | 9 × 4 | Distance to the same position in each angle |
| 060 | | Highlight (section 6.2) |

**DSI** (positions from 407):

| Pos | Len | Contents |
| --- | --- | --- |
| 000 | 4 | System clock |
| 004 | 4 | The sector of this pack |
| 008 | 4 | Distance to the last sector of the VOBU |
| 00C | 3 × 4 | Distance to the end of the first, second and third reference pictures |
| 018 | 2 | VOB number |
| 01B | 1 | Cell number |
| 01C | 4 | Time from the start of the cell |
| 020 | 2 | Interleave flags: bit 15 = before an interleaved block, bit 14 = in it, bit 13 = first VOBU of a unit, bit 12 = last VOBU of a unit |
| 022 | 4 | Distance to the end of the interleaved unit |
| 026 | 4 | Distance to the next interleaved unit |
| 02A | 2 | Length of the next interleaved unit |
| 02C | 4 | PTM of the first picture of the VOB |
| 030 | 4 | PTM of the last picture of the VOB |
| 034 | 8 × 8 | Two audio stop times for each stream |
| 074 | 8 × 8 | Two audio gap lengths for each stream |
| 0B4 | 9 × 6 | Seamless angles: distance (4) and length (2) |
| 0EA | 42 × 4 | VOBU search table |
| 192 | 8 × 2 | Distance to the first audio pack of each stream |
| 1A2 | 32 × 4 | Distance to the VOBU with the data of each sub-picture stream |

**VOBU search table:** the 42 entries are: the next VOBU with video; 19 VOBUs forward; the next VOBU; the previous VOBU; 19 VOBUs backward; the previous VOBU with video.

- The 19 times are 120, 60, 30, 10, 7.5, 7, 6.5, 6, 5.5, 5, 4.5, 4, 3.5, 3, 2.5, 2, 1.5, 1 and 0.5 s. The backward entries have the opposite order.
- Bit 31 = the VOBU has video. Bit 30 = there are more VOBUs between this entry and the entry that is nearer.
- 3FFFFFFFh = there is no such VOBU in the cell. For the first and the last entry, it is BFFFFFFFh.

### 5.5 Angles

![An interleaved block with three angles](images/dvd-video-angles.svg)

Angle cells are in an interleaved block. Each angle has its own VOB, cut into interleaved units. The units of the angles alternate on the disc. All angles have the same play time. A title has a maximum of 9 angles.

## 6 Sub-pictures and menus

### 6.1 Sub-picture unit

A sub-picture is a picture with 4 pixel values: 0 = background, 1 = pattern, 2 = emphasis 1, 3 = emphasis 2. Subtitles and menu buttons use it. A unit has a maximum of approximately 52 kB.

| Part | Contents |
| --- | --- |
| Header | Length of the unit (2), position of the commands (2) |
| Pixel data | First field (lines 1, 3, 5 …), then second field |
| Commands | One or more blocks |

**Pixel code:** a number of equal pixels *n* and a value *c* of 2 bits.

| *n* | Bits |
| --- | --- |
| 1 to 3 | 4: `nncc` |
| 4 to 15 | 8: `00nnnncc` |
| 16 to 63 | 12: `0000nnnnnncc` |
| 64 to 255 | 16: `000000nnnnnnnncc` |

*n* = 0 in the 16-bit code means "until the end of the line". Each line starts at a full byte.

**Command block:** a delay (2) in units of 1024 / 90 000 s, the position of the next block (2), and then commands. The last block points to itself.

| Code | Parameters | Command |
| --- | --- | --- |
| 00 | – | Show always, even if sub-pictures are off |
| 01 | – | Show |
| 02 | – | Stop |
| 03 | 2 bytes | The colour of each value, 4 bits each, in the order 3, 2, 1, 0: an index in the PGC colours |
| 04 | 2 bytes | The contrast of each value, in the same order. 0 = transparent, 15 = opaque |
| 05 | 6 bytes | Area: first column, last column, first line, last line, with 12 bits each |
| 06 | 4 bytes | Positions of the first field and the second field |
| 07 | Length and data | Change of colour and contrast in parts of the area |
| FF | – | End of the block |

### 6.2 Highlight

The highlight changes the colours of the sub-picture in the area of a button. Positions are from the start of the PCI data.

| Pos | Len | Contents |
| --- | --- | --- |
| 060 | 2 | Status: 0 = no buttons, 1 = new data, 2 = same as before, 3 = same as before, but with new commands |
| 062 | 4 | Start PTM |
| 066 | 4 | End PTM |
| 06A | 4 | End PTM for the selection |
| 06E | 2 | The number of button groups, and the display type of each group |
| 070 | 1 | First button number |
| 071 | 1 | The number of buttons |
| 072 | 1 | The number of buttons that the user can select with a number |
| 074 | 1 | The button that is selected at the start, or 0 |
| 075 | 1 | The button that is activated at the end, or 0 |
| 076 | 3 × 8 | Three colour sets |
| 08E | 36 × 18 | Buttons |

**Colour set:** the colours (2) and contrasts (2) for a selected button, then the same for an activated button. The structure is the same as for commands 03 and 04.

**Button:**

| Pos | Bits | Contents |
| --- | --- | --- |
| 0 | 7 and 6 | Colour set, 0 = none |
| 0 and 1 | Byte 0: 5 to 0. Byte 1: 7 to 4 | First column, 10 bits |
| 1 and 2 | Byte 1: 1 and 0. Byte 2: all | Last column, 10 bits |
| 3 | 7 and 6 | 1 = activate the button when it is selected |
| 3 and 4 | The same as for bytes 0 and 1 | First line |
| 4 and 5 | The same as for bytes 1 and 2 | Last line |
| 6 to 9 | 5 to 0 | The button for up, down, left and right |
| 10 to 17 | | One command |

A menu has a maximum of 36 buttons with one group, 18 with two groups and 12 with three groups. The groups are for the different displays: 4:3, letterbox, and pan and scan.

## 7 User operations

A bit with the value 1 stops the operation. The masks of the title, the PGC and the VOBU operate together.

| Bit | Operation | Bit | Operation |
| --- | --- | --- | --- |
| 0 | Search for a time | 13 | Audio menu |
| 1 | Search for a chapter | 14 | Angle menu |
| 2 | Play a title | 15 | Chapter menu |
| 3 | Stop | 16 | Resume |
| 4 | Go up | 17 | Select a button |
| 5 | Search in the title | 18 | Stop a still |
| 6 | Previous program | 19 | Pause |
| 7 | Next program | 20 | Change the audio |
| 8 | Fast forward | 21 | Change the sub-picture |
| 9 | Fast backward | 22 | Change the angle |
| 10 | Title menu | 23 | Change the karaoke mix |
| 11 | Root menu | 24 | Change the display mode |
| 12 | Sub-picture menu | | |

## 8 Virtual machine

### 8.1 General registers

A disc has 16 registers of 16 bits, GPRM 0 to 15. They are 0 at the start. A register can be a counter that adds 1 each second.

### 8.2 System registers

| Register | Contents | At the start |
| --- | --- | --- |
| 0 | Menu language | Player |
| 1 | Audio stream: 0 to 7, 15 = none | 15 |
| 2 | Sub-picture stream: 0 to 31, 62 = none, 63 = forced only. Bit 6 = show | 62 |
| 3 | Angle, 1 to 9 | 1 |
| 4 | Title on the disc | 1 |
| 5 | Title in the title set | 1 |
| 6 | PGC | – |
| 7 | Chapter | 1 |
| 8 | Selected button × 1024 | 1024 |
| 9 | Timer in seconds | 0 |
| 10 | The PGC for the end of the timer | – |
| 11 | Karaoke mix | 0 |
| 12 | Parental control: country | Player |
| 13 | Parental control: level 1 to 8, 15 = none | Player |
| 14 | Display. Bits 11 and 10: 0 = 4:3, 3 = 16:9. Bits 9 and 8: 0 = normal, 1 = pan and scan, 2 = letterbox | Player |
| 15 | Audio that the player can decode | Player |
| 16 | Audio language | FFFFh |
| 17 | Audio type | 0 |
| 18 | Sub-picture language | FFFFh |
| 19 | Sub-picture type: 1 = normal, 2 = large, 3 = for children, 5 to 7 = captions of the same types, 9 = forced, 13 to 15 = comments of the director | 0 |
| 20 | Region of the player: one bit for each region | Player |
| 21 to 23 | Reserved | – |

### 8.3 Command structure

A command has 8 bytes. Bits 7 to 5 of byte 0 are the type.

| Type | First byte | Function |
| --- | --- | --- |
| 0 | 00 | NOP, go to a line, break, parental level |
| 1 | 20 | Link in the same domain |
| 1 | 30 | Jump or call to a different domain |
| 2 | 4x, 5x | Set a system register |
| 3 | 6x, 7x | Calculate with a general register |
| 4 to 6 | 8x to Dx | Set, compare and link in one command |

- Bit 4 of byte 0 = 1: the set operation uses a constant (types 2 to 6).
- Byte 1: bit 7 = 1: the compare uses a constant. Bits 6 to 4 = the compare operation. Bits 3 to 0 = the link or jump.
- In a register byte, 00 to 0F = GPRM and 80h to 97h = system registers.

| Code | Compare | Set |
| --- | --- | --- |
| 1 | `&` (bits in common) | = |
| 2 | == | exchange |
| 3 | != | + |
| 4 | >= | − |
| 5 | > | × |
| 6 | <= | ÷ |
| 7 | < | remainder |
| 8 | | random, from 1 |
| 9 | | AND |
| 10 | | OR |
| 11 | | XOR |

### 8.4 Commands

*cc* = 0 or the compare bits of byte 1. "–" = 0.

| Bytes 0 and 1 | Bytes 2 to 7 | Command |
| --- | --- | --- |
| 00 *c*0 | – | NOP |
| 00 *c*1 | byte 7 = line | Go to a line |
| 00 *c*2 | – | Break: stop the commands |
| 00 *c*3 | byte 6 = level, byte 7 = line | Set the parental level for a time |
| 20 *c*1 | byte 6 bits 7 to 2 = button, byte 7 = code | Link, see the next table |
| 20 *c*4 | 6 and 7 = PGC | Link to a PGC |
| 20 *c*5 | byte 6 bits 7 to 2 = button, last 10 bits = chapter | Link to a chapter |
| 20 *c*6 | byte 6 bits 7 to 2 = button, byte 7 = program | Link to a program |
| 20 *c*7 | byte 6 bits 7 to 2 = button, byte 7 = cell | Link to a cell |
| 30 *c*1 | – | Exit |
| 30 *c*2 | byte 5 = title | Jump to a title of the disc |
| 30 *c*3 | byte 5 = title | Jump to a title of the title set |
| 30 *c*5 | 2 and 3 = chapter, byte 5 = title | Jump to a chapter |
| 30 *c*6 | section 8.5 | Jump to a menu or first play |
| 30 *c*8 | section 8.5 | Call a menu or first play, and keep the position |

For types 0 and 1, the first register of the compare is in byte 3 for "go to" and link commands, and in byte 6 for jumps. The second value is in bytes 4 and 5 (or in byte 7 for jumps).

| Link code | Target | Link code | Target |
| --- | --- | --- | --- |
| 00 | No link, only the button | 09 | Start of the PGC |
| 01 | Start of the cell | 0A | Next PGC |
| 02 | Next cell | 0B | Previous PGC |
| 03 | Previous cell | 0C | "Go up" PGC |
| 05 | Start of the program | 0D | Post commands |
| 06 | Next program | 10 | Resume after a call |
| 07 | Previous program | | |

### 8.5 Jump and call targets

Bits 7 and 6 of byte 5 give the target. Bits 3 to 0 of byte 5 give the menu type (section 3.5).

| Bits 7 and 6 | Target | Jump | Call |
| --- | --- | --- | --- |
| 0 | First play | – | byte 4 = resume cell |
| 1 | Disc menu by type | – | byte 4 = resume cell |
| 2 | Title set menu by type | byte 3 = title, byte 4 = title set | byte 4 = resume cell |
| 3 | Disc menu by PGC, bytes 2 and 3 | – | byte 4 = resume cell |

A call keeps the position in the title. The resume link goes back to it. If the resume cell is 0, the title continues where it stopped.

### 8.6 Set commands

| Byte 0 | Bytes | Command |
| --- | --- | --- |
| 41 | 3, 4, 5 = registers for audio, sub-picture, angle | Set the streams. Bit 7 of each byte = change this stream |
| 51 | 3, 4, 5 = values | The same with constants |
| 42, 52 | 2 and 3 = register or time, 4 and 5 = PGC | Set the timer |
| 43, 53 | 2 and 3 = source, byte 5 = register | Set a general register. Byte 5 bit 7 = counter |
| 44, 54 | 4 and 5 = source | Set the karaoke mix |
| 46, 56 | 4 and 5 = source | Select a button |
| 6*s* | byte 3 = register, byte 5 = source register | Set operation *s* |
| 7*s* | byte 3 = register, 4 and 5 = constant | Set operation *s* with a constant |

## 9 Limits

| Property | Maximum |
| --- | --- |
| Titles on a disc | 99 |
| Title sets | 99 |
| Chapters in a title | 99 in most players. The link command has 10 bits |
| Cells in a PGC | 255 |
| Commands in a PGC | 128 |
| Audio streams | 8 |
| Sub-picture streams | 32 |
| Angles | 9 |
| Buttons | 36 |
| Title VOB files in a title set | 9 |

## 10 Sources

- [DVD-Video information](http://dvd.sourceforge.net/dvdinfo/): an open description from the analysis of discs.
- [DVD-Video information, STN Software](http://stnsoft.com/DVD/): the newer version of the same pages.
- [DVD Technical Guide](https://www.cdrinfo.com/d7/content/dvd-technical-guide) by the research department of Pioneer, chapter 4: the audio rates and the track buffer.
- The `dc_dvd` library of DeckCast: [dvd.md](../modules/dvd.md).
