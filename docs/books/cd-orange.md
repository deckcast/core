# Orange: CD-R, CD-RW and multisession

This document describes recordable and rewritable CDs: the groove, the areas of the disc, the writing methods, multisession discs and the erase procedures.

DeckCast wrote this document. It is not the Orange Book of Philips and Sony. The sources are in section 11. The recorded signal is the same as for a pressed disc: see [cd-red.md](cd-red.md) and [cd-yellow.md](cd-yellow.md).

## 1 Conventions

- "ATIP" is Absolute Time In Pregroove.
- A *session* is a lead-in, a program area and a lead-out.
- *Finalize* means to write the lead-in and the lead-out of a session.
- SLI is the start time of the lead-in. SLO is the last possible start time of the lead-out. Both come from the ATIP.

## 2 The groove

- A blank disc has a spiral groove. The recorder follows it and writes in it.
- The groove has a sine-shaped wobble with an amplitude of approximately 30 nm. The frequency is 22.05 kHz at 1× speed.
- The wobble has a frequency modulation of ± 1 kHz. This modulation carries the ATIP.

### 2.1 ATIP frame

There are 75 ATIP frames in each second. A frame has 42 bits, and it uses biphase-mark modulation at 3150 bit/s.

| Bits | Contents |
| --- | --- |
| 4 | Synchronisation: `11101000` or `00010111` in half-bits |
| 24 | Minutes, seconds, frames (BCD) |
| 14 | CRC: x¹⁴ + x¹² + x¹⁰ + x⁷ + x⁴ + x² + 1, inverted |

### 2.2 Special information

In the lead-in, some ATIP frames hold parameters instead of a time. The most significant bits of the minutes, seconds and frames bytes show the type:

| Bits | Contents |
| --- | --- |
| 000 | Normal time |
| 100 | Normal time in the calibration, memory and lead-in areas |
| 101 | Special information 1: writing power, reference speed, application code, disc type and subtype |
| 110 | Special information 2: the start time of the lead-in |
| 111 | Special information 3: the last possible start time of the lead-out |
| 001, 010, 011 | Additional information for the write strategy |

- A frame with special information comes after each 9 normal frames.
- The disc type bit is 0 for CD-R and 1 for CD-RW.
- The application code tells if the disc is for all uses or only for consumer audio recorders.
- The start time of the lead-in also identifies the manufacturer of the disc.

## 3 Areas of the disc

![The areas of a CD-R, from the centre to the outer side](images/cd-r-areas.svg)

From the inner side to the outer side:

| Area | Use | Position |
| --- | --- | --- |
| PCA, test area | Laser power calibration. 100 parts of 15 ATIP frames | Starts 00:35:65 before SLI |
| PCA, count area | Shows which test parts are used | Starts 00:15:05 before SLI |
| PMA | A temporary table of contents | Starts 00:13:25 before SLI |
| Lead-in | The TOC of the session. It ends at 99:59:74 | Starts at SLI |
| Program area | The tracks | Starts at 00:00:00 |
| Lead-out | The end of the session | Starts at or before SLO |

A disc for high speeds can have a second calibration area at the outer side.

## 4 Optical power calibration

1. The recorder reads the recommended power from special information 1.
2. It writes a test pattern with different powers in one part of the test area.
3. It reads the asymmetry of the signal and selects the best power.
4. It writes in the applicable part of the count area. The next recorder can then find the first free part.

## 5 Program memory area (PMA)

The PMA keeps the track data until the session has a TOC. The information is in the Q channel. The recorder writes each item five times. Items are in groups of 10 frames.

| ADR | Contents |
| --- | --- |
| 1 | The number, the start time and the stop time of a track |
| 2 | Disc identification: a 6-digit number |
| 3 | Tracks that a player must skip, 21 maximum |
| 4 | Tracks to play again (cancels ADR 3) |
| 5 | Intervals that a player must skip, 40 maximum |
| 6 | Intervals to play again (cancels ADR 5) |

## 6 Packets and links

### 6.1 The link

![Packets in a track](images/cd-r-packets.svg)

When a recorder stops and starts, it makes a *link*. The link is in the 26th EFM frame after the sync of a section. The new recording can be a maximum of 4 EFM frames early, and the old recording can be a maximum of 4 EFM frames late.

CIRC spreads data over 108 EFM frames. Thus the data near a link has errors, and some blocks around it hold no user data:

| Block | Number | Mode byte, bits 7 to 5 |
| --- | --- | --- |
| Link block | 1 | 101 |
| Run-in blocks | 4 | 100, 011, 010, 001 |
| User data blocks | *n* | 000 |
| Run-out blocks | 2 | 111, 110 |

One packet thus has 7 blocks of overhead.

### 6.2 Fixed and variable packets

- *Fixed packets*: all packets of a track have the same number of user blocks. The usual size for CD-RW is 32.
- *Variable packets*: each packet has its own size.

A track with *N* fixed packets of *P* user blocks has this length:

```math
N \times (P + 7) - 5
```

### 6.3 Track descriptor

The pre-gap of a data track that a recorder wrote incrementally holds a track descriptor table. Its data starts with the letters `TDI`. The type byte of each track is:

| Value | Meaning |
| --- | --- |
| 00h | Audio |
| 80h | Uninterrupted data |
| 90h | Variable packets |
| 91h | Fixed packets |

The CONTROL field of a track with packets is 01x1b.

## 7 Writing methods

| Method | Description |
| --- | --- |
| Disc at once (DAO) | One recording from the lead-in to the lead-out. There are no links. Replication plants need this method for an audio master |
| Session at once (SAO) | One recording of a full session. More sessions can follow |
| Track at once (TAO) | One recording for each track. There is a link between two tracks. The TOC comes at the end |
| Packet writing | Many small recordings in one track |

## 8 Multisession discs

### 8.1 Layout

![A disc with three sessions](images/cd-r-sessions.svg)

- The first lead-out is 1 min 30 s long. All subsequent lead-outs are 30 s long.
- Track numbers continue in the next session. The disc has a maximum of 99 tracks.
- Each session has a TOC only for its own tracks.
- All sessions are finalized. The last session can be open.

### 8.2 Q channel mode 5

A lead-in of a multisession disc has mode 5 items in the Q channel, in addition to the normal TOC:

| POINT | MIN, SEC, FRAME | PMIN, PSEC, PFRAME |
| --- | --- | --- |
| B0h | The earliest start time of the next program area. FFh FFh FFh = no more sessions | The last possible start time of the lead-out |
| C0h (first lead-in only) | Special information 1 of the ATIP | The start time of the first lead-in (SLI) |
| B1h | Zero | The number of skip intervals and of skip tracks |
| B2h to B4h | Track numbers to skip, in all the bytes | |
| 01 to 40 | The end of a skip interval | The start of a skip interval |

- ZERO in item B0h holds the number of different mode 5 pointers.
- The skip items are only for audio sessions.
- A drive starts at the first session. It uses item B0h to find the next lead-in, and it continues until there is no next session.
- Mode 6 in the lead-in can hold the disc identification of the PMA.

### 8.3 File systems on multisession discs

- The file system of a new session starts in the first track of the session, 16 sectors after its start.
- It can refer to files in all earlier sessions. A computer reads only the last session.
- Addresses are for the full disc. They do not start again in each session.

A *hybrid disc* is a multisession disc with a first session from a pressing plant. An *enhanced CD* has audio in session 1 and data in session 2: see [cd-blue.md](cd-blue.md).

## 9 CD-RW

### 9.1 Differences from CD-R

- The recording layer changes its phase. The laser writes amorphous marks in a crystalline layer, and it can erase them again.
- The reflectivity is lower: 15 % to 25 % for the first discs. A player needs more amplification to read it.
- A disc accepts a minimum of 1000 overwrites.

| Subtype | Speed range |
| --- | --- |
| 0 | 1× to 4× |
| 1, High Speed | 4× to 10× |
| 2, Ultra Speed | 8× to 24× |
| 3, Ultra Speed + | 8× to 32× |

### 9.2 Overwrite rules

- In a track with packets, a new recording starts and stops only at the link positions that are there.
- An area without data is permitted only at the end of a reserved track and at the end of the program area.

### 9.3 Erase

| Operation | Effect |
| --- | --- |
| Physical erase | A constant laser power makes all marks crystalline. The area is blank again. Use it only for the calibration areas, because it decreases the number of possible overwrites |
| Logical erase | The recorder overwrites the area with a signal that has no information. The area counts as blank |
| Format | The recorder writes a lead-in, a track of empty packets and a lead-out. A computer can then write each packet at random |

A drive has two erase commands. *Full* erases all of the disc. *Minimal* erases only the PMA, the lead-in and the start of the program area. The remaining data stays on the disc, but the drive does not find it.

A logically erased area has these Q channel frames:

| Area | Contents |
| --- | --- |
| PMA | CONTROL, ADR, TNO, POINT and the times are 0. The ZERO field counts from 00 to 09 |
| Lead-in | Mode 0 in place of the TOC. The absolute time is the ATIP time. The mode 5 items stay, and item B0h has FFh in MIN, SEC and FRAME |
| Program area and lead-out | Mode 0, with the CONTROL value of an audio track or a data track |

## 10 Consumer audio discs

- Consumer audio recorders accept only discs with the application code for consumer audio.
- These recorders use the Serial Copy Management System (SCMS). It uses the copy bit in CONTROL:

| Copy bit | Meaning |
| --- | --- |
| 1 | Copy permitted |
| 0 | A protected original. One digital copy is permitted |
| Alternates at 9.375 Hz | A copy of a protected original. No more digital copies |

- A recorder can write its own identification (the RID code) in the Q channel. It has the manufacturer, the type and the serial number.

## 11 Sources

- [ECMA-394](https://archive.org/details/ECMA394): CD-R, multi-speed. This is a free standard.
- [ECMA-395](https://archive.org/details/ECMA395): CD-RW, Ultra Speed. This is a free standard.
- [Orange Book part II](https://archive.org/details/orange-book-part-ii) and [part III](https://archive.org/details/orange-book-part-iii), Philips: a check of the CD-R and CD-RW rules.
- The `dc_cd` library of DeckCast.
