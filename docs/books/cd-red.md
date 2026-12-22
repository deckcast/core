# Red: audio CD

This document describes the audio compact disc: the disc, the channel code, the error correction, the sub-channels, CD-TEXT, graphics and MIDI.

DeckCast wrote this document. It is not the Red Book of Philips and Sony, and it does not replace IEC 60908. The sources are in section 12.

## 1 Conventions

- "h" after a number shows a hexadecimal number. "BCD" is binary-coded decimal, with two digits in each byte.
- Bit 0 is the least significant bit. A field starts at position 0.
- A *frame* is 1/75 s: one *section* of 98 channel frames. A frame holds 588 stereo samples, which is 2352 bytes.
- A time is MM:SS:FF (minutes, seconds, frames).
- "Nominal" is the design value. A tolerance follows it when the tolerance is important to a program or a writer.

## 2 The disc

### 2.1 Dimensions

![The areas of a 120 mm CD, from the centre to the outer side](images/cd-disc-areas.svg)

| Property | 120 mm disc | 80 mm disc |
| --- | --- | --- |
| Outer diameter | 120 ± 0.3 mm | 80 ± 0.2 mm |
| Centre hole | 15.0 mm, +0.1 / −0 | the same |
| Thickness | 1.2 mm, +0.3 / −0.1 | the same |
| Clamping area, diameter | 26 mm to 33 mm | the same |
| Mass | 14 g to 33 g | 6 g to 16 g |
| Lead-in starts at or before | 46 mm diameter | the same |
| Program area starts | 50 mm, +0 / −0.4 | the same |
| Program area ends at or before | 116 mm | 75 mm |
| Lead-out | A minimum of 1 mm wide | the same |

### 2.2 The track

- The track is one spiral from the inner side to the outer side. The disc turns counter-clockwise when you look at the read side.
- The track pitch is 1.6 ± 0.1 µm.
- The linear velocity is constant. It is between 1.2 m/s and 1.4 m/s, and it changes by a maximum of 0.01 m/s on one disc.
- Pits and lands are 3 to 11 channel bits long. One channel bit takes 1 / 4.3218 MHz.

### 2.3 Optical properties

| Property | Value |
| --- | --- |
| Laser wavelength | 780 ± 10 nm |
| Numerical aperture | 0.45 ± 0.01 |
| Refractive index of the substrate | 1.55 ± 0.10 |
| Reflectivity | 70 % minimum |
| Birefringence | 100 nm maximum |
| Signal I3 / Itop | 0.3 to 0.7 |
| Signal I11 / Itop | 0.6 minimum |
| Asymmetry | ± 20 % maximum |
| Crosstalk | 50 % maximum |

The 3T signal has a frequency of 720 kHz. The 11T signal has a frequency of 196 kHz.

### 2.4 Quality limits

- The block error rate (BLER) is the number of channel frames with one or more bad symbols before C1 correction. It is less than 3 % when you average it over 10 s.
- There are fewer than 7 successive channel frames that C1 cannot correct.
- An air bubble has a maximum diameter of 100 µm. A black spot has a maximum diameter of 200 µm with birefringence and 300 µm without birefringence. The distance between adjacent defects along the track is a minimum of 20 mm.

## 3 Audio

- There are two channels, left first. The sample rate is 44.1 kHz. A sample is a 16-bit two's complement number.
- A recording can have pre-emphasis with time constants of 50 µs and 15 µs. The CONTROL field (section 6.2) shows it.
- The user data rate is 176 400 bytes in each second.

## 4 The channel code

### 4.1 Channel frame

![A channel frame: 588 channel bits](images/cd-channel-frame.svg)

A channel frame holds 6 stereo samples and has 588 channel bits:

| Part | Channel bits |
| --- | --- |
| Synchronisation pattern | 24 |
| Control symbol (1 × 14) | 14 |
| Data and parity symbols (32 × 14) | 448 |
| Merging bits (34 × 3) | 102 |
| Total | 588 |

- The synchronisation pattern is `100000000001000000000010`. It has two successive runs of 11 channel bits.
- There are 7350 channel frames in each second.

### 4.2 Eight-to-fourteen modulation (EFM)

- EFM changes each 8-bit symbol to a pattern of 14 channel bits. A channel bit 1 is a pit edge.
- There are a minimum of 2 zeros and a maximum of 10 zeros between two ones.
- Three merging bits join two patterns. The encoder selects them to obey the run-length limits and to keep the low-frequency content small.
- ECMA-130, Annex D, has the full table of the 256 patterns.

### 4.3 Control symbols

![A section: 98 channel frames with one control symbol each](images/cd-section.svg)

Each channel frame carries one control symbol. The 98 control symbols of a section make the sub-channel. The first two symbols are special patterns that are not in the EFM table:

| Symbol | Pattern |
| --- | --- |
| S0 | `00100000000001` |
| S1 | `00000000010010` |

The other 96 symbols each hold one bit of the sub-channels P, Q, R, S, T, U, V and W. P is the most significant bit.

## 5 Error correction (CIRC)

![The CIRC encoder](images/cd-circ.svg)

CIRC is two Reed-Solomon codes with interleaving between them. Both codes use GF(2⁸) with the polynomial x⁸ + x⁴ + x³ + x² + 1. The primitive element α is 2.

An encoder does these steps on the 24 bytes of each channel frame:

1. Delay the even samples by two frames. Put the bytes of the even samples and the odd samples in separate groups.
2. Calculate the four Q parity symbols. This is the C2 code, (28, 24). The parity symbols go in the middle of the frame.
3. Delay symbol *n* (0 to 27) by 4 × *n* channel frames.
4. Calculate the four P parity symbols. This is the C1 code, (32, 28).
5. Delay each second symbol by one channel frame.
6. Invert all bits of the P and Q parity symbols.

The parity symbols make these four sums zero, for the *n* symbols *s* of a code word (*n* = 28 for C2 and 32 for C1):

```math
\sum_{i=0}^{n-1} s_i \, \alpha^{k(n-1-i)} = 0 \qquad k = 0, 1, 2, 3
```

The delay of the interleave is between 3 and 108 channel frames. C1 corrects small random errors and marks bad frames. C2 corrects long bursts. When C2 cannot correct a sample, a player interpolates.

## 6 The P and Q sub-channels

### 6.1 P channel

P is a simple flag for players without a Q decoder.

- P is 1 before the start of a track for 2 s or for the length of the pause, if the pause is longer.
- P is 0 while the track plays.
- In the lead-out, P is 0 for 2 s to 3 s. Then it changes between 0 and 1 at 2 Hz ± 2 %.

### 6.2 Q channel

One section has 96 Q bits, most significant bit first:

| Bits | Field | Contents |
| --- | --- | --- |
| 4 | CONTROL | The type of the track |
| 4 | ADR | The mode of the data field |
| 72 | DATA | The contents, which depend on ADR |
| 16 | CRC | x¹⁶ + x¹² + x⁵ + 1 over the first 80 bits, with all CRC bits inverted on the disc |

CONTROL:

| Value | Meaning |
| --- | --- |
| 00x0 | Two audio channels without pre-emphasis |
| 00x1 | Two audio channels with pre-emphasis |
| 01x0 | Data track, recorded uninterrupted |
| 01x1 | Data track, recorded incrementally (see [cd-orange.md](cd-orange.md)) |
| 1xxx | Broadcast use, or four channels in old documents |

The bit "x" is the copy bit. 0 = copy prohibited. 1 = copy permitted.

### 6.3 Mode 1: position

Mode 1 is in a minimum of 9 of 10 successive sections.

In the program area and the lead-out:

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 1 | CONTROL, ADR | ADR = 1 |
| 1 | 1 | TNO | 01 to 99 (BCD). AAh in the lead-out |
| 2 | 1 | INDEX | 00 = pause. 01 to 99 = parts of the track |
| 3 | 3 | Relative time | The time in the track. It counts down to 0 in a pause |
| 6 | 1 | ZERO | 00h |
| 7 | 3 | Absolute time | The time from the start of the program area |
| 10 | 2 | CRC | |

- The absolute time is 00:00:00 at the start of the program area. The first track starts with a pause of 2 s to 3 s, usually 2 s. Its audio then starts at 00:02:00, which computers call logical block address 0.
- A track is a minimum of 4 s long, without its pause.
- INDEX 1 is the start of the track.

In the lead-in, mode 1 carries the table of contents (TOC). TNO is 00, and POINT is in the position of INDEX:

| POINT | PMIN, PSEC, PFRAME |
| --- | --- |
| 01 to 99 | The start time of the track (INDEX 1) |
| A0h | PMIN = the first track number. PSEC = the disc type: 00 = audio or data, 10h = CD-i, 20h = CD-ROM XA |
| A1h | PMIN = the last track number |
| A2h | The start time of the lead-out |

The disc repeats each TOC item three times, and it repeats the full TOC until the end of the lead-in. A start time in the TOC has a tolerance of ± 1 s.

### 6.4 Mode 2: catalogue number

Mode 2 carries the media catalogue number (MCN, the UPC or EAN code of the disc): 13 BCD digits, 12 zero bits and the 8-bit AFRAME (the frame part of the absolute time). If a disc uses mode 2, it is in a minimum of 1 of 100 successive sections. The number is the same on the full disc.

### 6.5 Mode 3: ISRC

Mode 3 carries the ISRC of the track:

| Bits | Contents |
| --- | --- |
| 5 × 6 | Characters 1 to 5: country and owner. 0 to 9 = 0 to 9, A to Z = 17 to 42 |
| 2 | 0 |
| 7 × 4 | Characters 6 to 12, BCD: year and serial number |
| 4 | 0 |
| 8 | AFRAME |

If a track uses mode 3, it is in a minimum of 1 of 100 successive sections. The ISRC changes only immediately after TNO changes.

The other modes are for recordable discs. See [cd-orange.md](cd-orange.md).

## 7 The R to W sub-channels

### 7.1 Packs

- Each section has 96 symbols of 6 bits. R is the most significant bit. The rate is 43.2 kbit/s.
- 24 symbols make a *pack*. 4 packs make a *packet*. There are 300 packs in each second.

| Symbol | Contents |
| --- | --- |
| 0 | MODE (bits 5 to 3), ITEM (bits 2 to 0) |
| 1 | INSTRUCTION |
| 2, 3 | Q parity: a (4, 2) Reed-Solomon code over symbols 0 to 3 |
| 4 to 19 | DATA |
| 20 to 23 | P parity: a (24, 20) Reed-Solomon code over symbols 0 to 23 |

Both codes use GF(2⁶) with the polynomial x⁶ + x + 1. Calculate Q first, because P includes the Q symbols.

### 7.2 Interleaving

1. Exchange symbols 1 and 18, 2 and 5, 3 and 23.
2. Delay symbol *j* by (*j* mod 8) packs.

Symbol 0 has no delay. Thus a reader can see the mode of a pack before it removes the interleave.

### 7.3 Modes

| Symbol 0 | MODE / ITEM | Use |
| --- | --- | --- |
| 00h | 0 / 0 | Empty pack. All symbols are 0 |
| 08h | 1 / 0 | Line graphics |
| 09h | 1 / 1 | TV graphics (CD+G) |
| 0Ah | 1 / 2 | Extended TV graphics (CD+EG), together with 09h |
| 10h to 17h | 2 / 0 to 7 | CD-TEXT in the program area. IEC 60908 gives two different lists of the item numbers |
| 18h | 3 / 0 | MIDI (CD+MIDI) |
| 38h | 7 / 0 | User-defined |

A decoder ignores the modes that it does not know. This keeps old players compatible.

## 8 CD+G: TV graphics

The picture memory has 300 × 216 pixels: 50 × 18 cells ("fonts") of 6 × 12 pixels. A pixel has 4 bits. The visible part is columns 1 to 48 and rows 1 to 16, which is 288 × 192 pixels. The rest is a border.

| INSTRUCTION | Name | DATA |
| --- | --- | --- |
| 1 | Preset memory | Symbol 4: colour. Symbol 5: repeat count. Fill the memory with the colour |
| 2 | Preset border | Symbol 4: colour |
| 6 | Write font | See below |
| 20 | Scroll with preset | Symbol 4: colour. Symbols 5 and 6: horizontal and vertical movement |
| 24 | Scroll with copy | The same, but the pixels that leave one side come back on the other side |
| 28 | Define transparency | One value for each colour: 0 = graphics only, 63 = video only |
| 30 | Load colour table 0 to 7 | 8 colours, 2 symbols each |
| 31 | Load colour table 8 to 15 | 8 colours, 2 symbols each |
| 38 | Exclusive-or font | See below |

**Write font and exclusive-or font:**

| Symbol | Contents |
| --- | --- |
| 4 | Bits 5 and 4: channel, upper bits. Bits 3 to 0: colour 0 |
| 5 | Bits 5 and 4: channel, lower bits. Bits 3 to 0: colour 1 |
| 6 | Row, 0 to 17 |
| 7 | Column, 0 to 49 |
| 8 to 19 | 12 pixel lines. Bit 5 is the left pixel. A bit 0 selects colour 0, and a bit 1 selects colour 1 |

The exclusive-or font combines the colour with the pixel in the memory. A player without a channel selector draws channels 0 and 1 only.

**Load colour table:** the first symbol of a colour holds red (bits 5 to 2) and the upper two bits of green (bits 1 and 0). The second symbol holds the lower two bits of green (bits 5 and 4) and blue (bits 3 to 0).

**Scroll:** bits 5 and 4 give the direction of a movement of one cell: 0 = none, 1 = right or down, 2 = left or up. The other bits give a fine offset: 0 to 5 pixels horizontally, 0 to 11 pixels vertically.

## 9 CD+EG: extended graphics

CD+EG adds a second picture memory. A CD+G player sees only the 09h packs, and it shows a normal CD+G picture.

### 9.1 States

- **One plane, 256 colours.** The two memories make one 8-bit pixel. The secondary memory has the upper 4 bits. The colour table has 256 entries of 6 + 6 + 6 bits.
- **Two planes, 16 colours each.** Each memory has its own colour table (4 + 4 + 4 bits) and its own border. The player shows one plane, or the sum of both.

### 9.2 Instructions of ITEM 2

| INSTRUCTION | Name | State |
| --- | --- | --- |
| 3 | Memory control | Both |
| 6 | Write additional font to the secondary memory | One plane |
| 14 | Exclusive-or additional font to the secondary memory | One plane |
| 16, 17 | Load colours 0 to 7 and 8 to 15, upper 4 bits | Both |
| 18 to 47 | Load 8 colours from (instruction − 16) × 8, upper 4 bits | One plane |
| 48 to 63 | Load 16 colours from (instruction − 48) × 16, lower 2 bits | One plane |

The fonts and the colours use the layouts of section 8. In instructions 48 to 63, each symbol holds the lower bits of one colour: red in bits 5 and 4, green in bits 3 and 2, blue in bits 1 and 0.

### 9.3 Memory control

Symbol 4 has the display memory in bits 3 and 2, and the working memory in bits 1 and 0. Symbol 5 is a copy.

| Value | Display memory | Working memory: ITEM 1 instructions change |
| --- | --- | --- |
| 00 | One plane, 256 colours | Nothing (only CD+G players use them) |
| 01 | Primary | Primary |
| 10 | Secondary | Secondary |
| 11 | The sum of both. Limit each component to 15 | Both |

In the one-plane state, only the working memory values 00 and 11 have a meaning. A memory control for the one-plane state also activates the colours that were loaded before it.

IEC 60908 does not give the initial state. Start with display = primary and working = primary, which is the same as CD+G.

### 9.4 Rules for a writer

1. Send each memory control two times.
2. Send it at the start of each track, at each change of state, and at the end of each group of colour loads.
3. Repeat the last memory control in place of empty packs.
4. In the one-plane state, load colours 0 to 15 with the ITEM 1 instructions and with the ITEM 2 instructions. Use the same values.

## 10 CD+MIDI

| Symbol | Contents |
| --- | --- |
| 0 | 18h |
| 1 | The number of MIDI bytes in the pack, 0 to 12 |
| 4 to 19 | A 96-bit field that holds up to 12 bytes, most significant bit first. Unused bits are 0 |

- The bytes are a MIDI 1.0 stream. A message can continue in the next pack.
- Pack *k* of a track plays at *k* / 300 s. There is no time stamp.
- 12 successive packs hold a maximum of 125 MIDI bytes. This is the speed of a MIDI cable. Use a maximum of 110 bytes to permit players with pitch control.

## 11 CD-TEXT

### 11.1 Position

CD-TEXT in the lead-in uses the R to W channels in *mode 4*. Four packs of 18 bytes (24 symbols of 6 bits each) are in each section. The writer repeats the full set of packs until the end of the lead-in.

### 11.2 Pack

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 1 | ID1 | The type of the pack |
| 1 | 1 | ID2 | Bit 7: extension, 0. Bits 6 to 0: the track number of the first character. 0 = the disc |
| 2 | 1 | ID3 | The sequence number in the block, from 0 |
| 3 | 1 | ID4 | Bit 7: double-byte characters. Bits 6 to 4: block number. Bits 3 to 0: the number of characters of this string that are in earlier packs, 15 maximum |
| 4 | 12 | Text | |
| 16 | 2 | CRC | x¹⁶ + x¹² + x⁵ + 1 over positions 0 to 15, inverted |

| ID1 | Contents |
| --- | --- |
| 80h | Title |
| 81h | Performer |
| 82h | Songwriter |
| 83h | Composer |
| 84h | Arranger |
| 85h | Message |
| 86h | Disc identification |
| 87h | Genre: a 2-byte code, then text |
| 88h | TOC information |
| 89h | Second TOC information |
| 8Ah to 8Ch | Reserved |
| 8Dh | Closed information. Players do not show it |
| 8Eh | UPC/EAN of the disc and ISRC of the tracks |
| 8Fh | Size information of the block |

### 11.3 Strings

- A string ends with a null character: 00h, or 0000h for double-byte characters. The next string follows immediately, and it can start in the same pack.
- If one track has a string of a type, all tracks have a string of that type. An empty string has only the null character.
- A string that contains only a tab character means "the same as the previous track". Double-byte text uses two tab characters.

### 11.4 Blocks

- One block holds one language. There are a maximum of 8 blocks.
- A block has a maximum of 256 packs. All blocks together have a maximum of 2048 packs. A recommended maximum is 512 packs.
- All text of a block has one character set.

### 11.5 Size information

Three packs of type 8Fh are the last packs of each block. Their 36 text bytes hold:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | Character set: 00h = ISO 8859-1, 01h = ASCII, 80h = Music Shift-JIS |
| 1 | 1 | First track number |
| 2 | 1 | Last track number |
| 3 | 1 | Copyright flags |
| 4 | 16 | The number of packs of each type, 80h to 8Fh |
| 20 | 8 | The last sequence number of each block. 0 = the block is not there |
| 28 | 8 | The language code of each block. 09h = English. EBU Tech 3258 has the list |

In these packs, ID2 is the position of the pack: 0, 1 or 2.

## 12 Sources

- [ECMA-130](https://ecma-international.org/publications-and-standards/standards/ecma-130/), 2nd edition: the disc, EFM, CIRC and the Q channel. This is a free standard.
- [IEC 60908](https://archive.org/details/red-book-audio-recording-compact-disc-digital-audio-system-iec-60908-second-edit), 2nd edition: audio, ISRC, graphics and MIDI.
- [CD-TEXT mode](https://archive.org/details/cd-text-mode-3122-783-00591-cdtext-10) and [sub-code channels R to W](https://archive.org/details/cd-da-subcode-channels-r-w-3122-783-005810-rwnov-1991), Philips and Sony.
- The `dc_cd` library of DeckCast, which reads and writes these structures. See [../modules/cd.md](../modules/cd.md).
