# DVD: recordable and rewritable discs

This document describes DVD-R, DVD-RW, DVD+R, DVD+RW, their dual-layer versions (DL), and DVD-RAM: how each disc gives the position before the recording, where its areas are, and how a recorder adds data.

DeckCast wrote this document. It is not a book of the DVD Forum or the DVD+RW Alliance. The sources are free standards and a technical guide of Pioneer: see section 9.

## 1 Conventions

- The conventions are the same as in [dvd-physical.md](dvd-physical.md). The sectors, the ECC blocks and the channel code are also the same.
- Sector numbers are hexadecimal in the area tables. The number of sectors is decimal.
- All positions are for a disc of 120 mm.

## 2 The formats

| Format | Write | Layers | Reflectivity | Capacity or user sectors | Position information |
| --- | --- | --- | --- | --- | --- |
| DVD-R | Once | 1 | 45 % to 85 % | 4.7 GB | Land pre-pits |
| DVD-RW | Many times | 1 | 18 % to 30 % | 4.7 GB | Land pre-pits |
| DVD-R DL | Once | 2 | 16 % to 27 % | 8.54 GB | Land pre-pits |
| DVD-RW DL | Many times | 2 | 5 % to 10 % | 8.54 GB | Land pre-pits |
| DVD+R | Once | 1 | 45 % to 85 % | 2 295 104 | Groove wobble (ADIP) |
| DVD+R DL | Once | 2 | 16 % to 30 % | 2 × 2 086 912 | Groove wobble (ADIP) |
| DVD+RW | Many times | 1 | 18 % to 30 % | 2 295 104 | Groove wobble (ADIP) |
| DVD-RAM | Many times | 1 | 15 % to 25 % | 2 295 072 | Pressed headers |

- DVD-R, DVD-RW, DVD+R and DVD+RW use a groove with a pitch of 0.74 µm. The recorder writes in the groove.
- DVD-RAM uses the groove and the land between the grooves. The pitch is 0.615 µm.
- The recording layer of DVD-RW, DVD+RW and DVD-RAM changes its phase. A short pulse of high power melts the material, and it becomes amorphous (dark). Medium power makes it crystalline (bright) again.

**First versions of the DVD Forum discs:**

| Disc | Version | Date | Capacity of a side |
| --- | --- | --- | --- |
| DVD-R | 1.0 | July 1997 | 3.95 GB |
| DVD-R for Authoring | 2.0 | February 2000 | 4.7 GB |
| DVD-R for General | 2.0 | May 2000 | 4.7 GB |
| DVD-RW | 1.0 | November 1999 | 4.7 GB |
| DVD-RW | 1.1 | September 2000 | 4.7 GB |
| DVD-RAM | 1.0 | 1997 | 2.6 GB |
| DVD-RAM | 2.0 | 1999 | 4.7 GB |

*DVD-R for General* is the usual disc. *DVD-R for Authoring* is for studios. The two discs need a different laser and have different addresses, so a recorder for one of them cannot write the other one. This document describes the disc for General.

## 3 DVD-R and DVD-RW

### 3.1 Land pre-pits

The groove has a small wobble for the speed control. Pits on the land between the grooves give the position. This is the *pre-pit* information.

- One sync frame has 8 periods of the wobble. The pre-pits are at the first three periods.
- There is one group of three possible pre-pits in each pair of sync frames.

| Pits | Meaning |
| --- | --- |
| 111 | Start, in an even sync frame |
| 110 | Start, in an odd sync frame |
| 101 | Data bit 1 |
| 100 | Data bit 0 |

- A pre-pit block goes with one ECC block.
- Its first part has the ECC block address (3 bytes) and 3 parity bytes.
- Its second part has a field number (1 byte), information (6 bytes) and 3 parity bytes.

| Field | Contents |
| --- | --- |
| 0 | ECC block address |
| 1 | Application code and physical data |
| 2 | Recommended power and write strategy |
| 3 and 4 | Manufacturer |
| 5 | Write strategy |

The ECC block address is the bit-inverted value of bits 23 to 4 of the sector number.

### 3.2 Areas

| First sector | Area | Use |
| --- | --- | --- |
| Before the lead-in | Power calibration area (PCA) | The recorder tests its laser power. 7088 sectors |
| Before the lead-in | Recording management area (RMA) | The recorder keeps the state of the disc |
| 022FA0 | Lead-in: initial zone | |
| 02E200 | Lead-in: buffer 0 | |
| 02E400 | Lead-in: format information of the blank disc | 3072 sectors |
| 02F000 | Lead-in: reference code | 32 sectors |
| 02F020 | Lead-in: buffer 1 | 480 sectors |
| 02F200 | Lead-in: control data | 3072 sectors |
| 02FE00 | Lead-in: extra border zone | 512 sectors |
| 030000 | Data area | |
| After the data | Lead-out | |

### 3.3 Recording management data (RMD)

A copy of the RMD uses one ECC block. The recorder adds a new copy when the state of the disc changes. The last copy is the valid one. The RMD has:

- The state of the disc, and the identification of the disc
- The results of the power calibration
- The start of each border-out area
- The start and the last recorded address of each RZone

### 3.4 Write modes

| Mode | Discs | Description |
| --- | --- | --- |
| Disc at once | R, RW | The recorder writes the lead-in, the data and the lead-out without a stop |
| Incremental | R, RW | The recorder writes the data in parts |
| Restricted overwrite | RW | The recorder replaces full ECC blocks on a formatted disc |

**RZone:** an area that the recorder reserves for data. It is the DVD name for a track. A maximum of two RZones can be open at the same time.

**Linking:** a stop and a new start damage some data. There are three methods to connect the parts:

| Method | Loss |
| --- | --- |
| 2K link | 2048 bytes: one sector |
| 32K link | 32 768 bytes: one ECC block |
| Lossless link | No loss. The recorder continues exactly where it stopped |

### 3.5 Laser pulses

Heat makes the marks, so a long constant pulse gives a mark that is too wide at its end. The recorder thus divides the pulse. This is the *write strategy*.

| Part of the pulse | Purpose |
| --- | --- |
| Top pulse | Starts the mark. A mark of 3 channel bits has only this pulse |
| Multi-pulse train | One short pulse for each more channel bit |
| Cooling pulse | Only DVD-RW: stops the heat at the end of the mark |

DVD-R uses two power levels: write and bias. DVD-RW uses three, because it must also erase the old marks. The pre-pit fields 2 and 5 can give the best values for the disc.

### 3.6 Borders

![A DVD-R with two borders](images/dvd-r-borders.svg)

A border closes a part of the disc, so that a read-only drive can read it. It is the DVD name for a session. A *border zone* has a border-out and the border-in of the next part.

| First sector of the border-out | First border zone | Other border zones |
| --- | --- | --- |
| 03FF00 to 0B25FF | 1792 ECC blocks (56 MB) | 384 ECC blocks (12 MB) |
| 0B2600 to 1656FF | 2368 ECC blocks (74 MB) | 480 ECC blocks (15 MB) |
| 165700 and more | 2944 ECC blocks (92 MB) | 608 ECC blocks (19 MB) |

- A border-out starts at an ECC block. It starts with 5 copies of the RMD.
- A border-out has three markers. They tell a drive whether a next part exists.
- The border-in has the updated format information.

### 3.7 Dual layer: DVD-R DL and DVD-RW DL

The disc uses the opposite track path: see [dvd-physical.md](dvd-physical.md), section 6.2. The tables show a blank disc.

| Area, layer 0 | First sector | ECC blocks |
| --- | --- | --- |
| Inner disc test | 01F880 | 581 |
| Recording management | 021CE0 | 629 |
| Lead-in | 024440 | 3004 |
| Data | 030000 | 130 806 |
| Fixed middle | 22EF60 | 1088 |
| Outer disc test | 233360 | 1091 |

| Area, layer 1 | First sector | ECC blocks |
| --- | --- | --- |
| Outer disc test | DC6490 | 1091 |
| Fixed middle | DCA8C0 | 1662 |
| Data | DD10A0 | 129 926 |
| Lead-out | FCC900 | 3311 |
| Recording management | FDA5D0 | 189 |
| Inner disc test | FDBF50 | 581 |

- The manufacturer sets the exact end of the data on layer 0, and the start of the data and of the lead-out on layer 1.
- The minimum mark is 440 nm instead of 400 nm, because a channel bit is 146.7 nm long.
- If the disc is not full, the recorder can write a *shifted middle* area nearer to the centre. The jump to layer 1 is then earlier.

**Layer jump recording:** a read-only drive cannot read past the empty part of a layer. In the usual order, the recorder must fill all of layer 0 before it uses layer 1. In layer jump recording, it uses the two layers in turns, so that the recorded areas always end at the same radius.

![Layer jump recording](images/dvd-r-layer-jump.svg)

- The recorder writes on layer 0 up to the *layer jump address*. Then it continues on layer 1, back in the direction of the centre.
- The sector number on layer 1 after a jump is the bit-inverted value of the layer jump address.
- The next part starts on layer 0 immediately after the layer jump address.
- The recorder can use a constant *jump interval*, or set each jump address.
- A border zone on layer 0 has an equal zone on layer 1 at the same radius. It is the *superficial border zone*.

| Disc | Write modes | RMD |
| --- | --- | --- |
| DVD-R DL | Disc at once, incremental | Format 1. A maximum of 2302 RZones |
| | Incremental with layer jump | Format 4. It also has the layer jump address of each RZone. A maximum of 1149 RZones |
| DVD-RW DL | Restricted overwrite, with or without layer jump | Formats 2 and 3 |

DVD-RW DL divides the recording management area into 5 segments of 28 sets. A set has 5 equal copies of the RMD. The first set of a segment has format 2: it points to the valid set. The other sets have format 3: they have the state of the disc, the jump addresses and an optional map of the defects.

## 4 DVD+R

### 4.1 Address in pre-groove (ADIP)

The groove has a wobble with a period of 32 channel bits (4.2656 µm). The phase of the wobble changes to give the data.

- 93 wobbles go with two sync frames. 8 of them carry data.
- An ADIP word goes with four physical sectors. It has 52 units: one sync unit and 51 data bits.

| Bits | Contents |
| --- | --- |
| 1 | Reserved |
| 2 to 23 | Address: the sector number divided by 4 |
| 24 to 31 | Auxiliary byte |
| 32 to 51 | Parity: RS (13, 8) with symbols of 4 bits |

256 auxiliary bytes make one table with the physical format information, the recommended power and the write strategies.

### 4.2 Areas

| First sector | Sectors | Area |
| --- | --- | --- |
| 023080 | 16 384 | Inner disc test |
| 027080 | 1024 | Run-in |
| 027480 | 4096 | Test counter |
| 028480 | 4096 | Disc administration |
| 029480 | 4096 | Table of contents |
| 02A480 | 14 848 | Lead-in: guard 1 |
| 02DE80 | 4096 | Lead-in: reserved 1 |
| 02EE80 | 64 | Lead-in: reserved 2 |
| 02EEC0 | 256 | Lead-in: inner disc identification |
| 02EFC0 | 64 | Lead-in: reserved 3 |
| 02F000 | 32 | Lead-in: reference code |
| 02F020 | 480 | Lead-in: buffer 1 |
| 02F200 | 3072 | Lead-in: control data |
| 02FE00 | 512 | Lead-in: buffer 2 |
| 030000 | 2 295 104 maximum | Data |
| 260540 | 768 | Lead-out: buffer 3 |
| 260840 | 256 | Lead-out: outer disc identification |
| 260940 | 4096 minimum | Lead-out: guard 2 |
| 261940 | 4096 | Outer administration |
| 262940 | 4096 | Outer test counter |
| 263940 | 16 384 | Outer disc test |

The positions of the lead-out are for a full disc.

### 4.3 Sessions

![The sessions of a DVD+R](images/dvd-plus-r-sessions.svg)

A disc can have a maximum of 191 sessions.

| Session | Starts with | Ends with |
| --- | --- | --- |
| First | Lead-in | Closure |
| Middle | Intro | Closure |
| Last (final) | Intro | Lead-out |

| Area | Parts |
| --- | --- |
| Intro, 1024 sectors | Buffer A (64), session identification (256), session control data (640), buffer B (64) |
| Closure, 1024 sectors | Buffer C (768), session identification (256) |

- The area bits in the ID of the intro and the closure sectors show "data area".
- A new session changes the table of contents: the recorder writes the next ECC block with the list of all the closed sessions.
- A track is a *fragment*. A fragment starts at an ECC block.
- Links between ECC blocks are lossless.

## 5 DVD+R DL

- The disc uses the opposite track path: see [dvd-physical.md](dvd-physical.md), section 6.2.
- Each layer has 2 086 912 user sectors. The lead-out on layer 1 starts at FD0000, or before if the disc is not full.
- The recorder can set the layer jump at an earlier position. It must be at the end of an ECC block. The recorder writes the last sector of layer 0 in the table of contents and in the control data.
- Before it writes the first block on layer 1, the recorder writes 4 ECC blocks in the middle area of layer 1.
- An 80 mm disc has 649 728 user sectors on each layer.

DVD+RW DL has the same structure on rewritable material (ECMA-374).

## 6 DVD+RW

- The ADIP is the same as for DVD+R.
- The recorder can replace any ECC block. Links are lossless. The smallest unit is one ECC block, so a change of one sector needs a read of the block first.
- There are no sessions.

**Background format:** the recorder first writes only the lead-in. The disc is then ready for use. In the free time, the recorder fills the empty part of the data area with zeros (*de-icing*). When all of the area is full, it writes the lead-out.

If you eject the disc before the end, the recorder writes a temporary lead-out after the last data. The temporary lead-out has a minimum of 64 ECC blocks. The recorder can replace it later.

The inner disc identification area keeps the state of the format: a map of the recorded blocks and the last address.

## 7 DVD-RAM

DVD-RAM is made for use as a removable drive. It has defect management and no lead-out after the data.

### 7.1 Sectors and zones

- Each sector has a pressed header with its address. The recorder writes the data after it.
- The header has the address of the next land sector two times, and then the address of the next groove sector two times. The first pair is half a track to the outer side of the groove, and the second pair is half a track to the inner side. The drive can thus read them from the groove and from the land.
- The groove has a wobble with a period of 186 channel bits. The drive counts the periods to find the next header.
- The groove has a depth of approximately λ/6*n* (70 nm), where *n* is the refractive index of the substrate. At this depth, the land and the groove do not disturb each other.
- A groove track is one turn, then a land track follows, and so on.
- The data area has 35 zones. Each zone has 1568 tracks, but the last zone has 1792 tracks. The disc has a constant speed in a zone.
- Zone 0 has 25 sectors in a track. Each next zone has one more. Zone 34 has 59.
- An 80 mm disc has 14 zones.
- The user data rate is 22.16 Mbit/s at 2× speed.
- The older disc of 2.6 GB has a pitch of 0.74 µm and 24 zones, with 17 to 40 sectors in a track. Its rate is 11.08 Mbit/s.

![A sector of a DVD-RAM](images/dvd-ram-sector.svg)

| Field | Bytes | Use |
| --- | --- | --- |
| Header | 128 | The land address and the groove address, two times each, pressed |
| Mirror | 2 | Flat surface |
| Gap | 10 to 10.9 | Time for the drive to change to write |
| Guard 1 | 20 to 27 | Protects the start of the sector |
| VFO | 35 | A regular pattern for the clock of the drive |
| Pre-sync | 3 | Shows the start of the data |
| Data | 2418 | A physical sector, as on a pressed DVD |
| Postamble | 1 | Ends the last code word |
| Guard 2 | 48 to 55 | Protects the end of the sector |
| Buffer | 24.1 to 25 | Space for the tolerance of the length |

A sector always has 2697 bytes of 16 channel bits. The recorder changes the length of the gap and of guard 1 at random, and it also inverts the signal at random. Guard 2 and the buffer compensate for the difference. The marks are thus not always at the same position, and the material lasts longer.

### 7.2 Areas

| First sector | Area |
| --- | --- |
| 02F000 | Reference code, pressed |
| 02F200 | Control data, pressed |
| 030200 | Disc test and drive test |
| 030F00 | Disc identification |
| 030F80 | Defect management areas 1 and 2 |
| 031000 | Data area: spare blocks, then user blocks |
| 265F60 | Defect management areas 3 and 4 |
| 266020 | Lead-out |

### 7.3 Defect management

- A disc has 143 442 user blocks of 32 768 bytes. The primary spare area has 800 blocks. An 80 mm disc has 320.
- The user can add a supplementary spare area at the end of the user area.
- The four defect management areas have the same contents. If one is damaged, use another one.

| Method | When | Effect |
| --- | --- | --- |
| Slipping | At the format of the disc | The logical sectors skip the bad sectors. This does not make the drive slower |
| Linear replacement | In use | A spare block replaces the bad block. The drive must move to the spare area |

## 8 File system

These rules are for a disc that a DVD recorder and a computer both use. The file system is UDF 2.00. The minimum versions to read and to write are also 2.00. The structures are in [dvd-filesystem.md](dvd-filesystem.md), but UDF 2.00 uses `NSR03` and descriptor version 3.

A DVD-Video disc is different. It uses UDF 1.02, also on a recordable disc.

| Use | DVD-ROM | DVD-R for General | DVD-RW | DVD-RAM |
| --- | --- | --- | --- | --- |
| DVD-Video | UDF with ISO 9660 | the same | the same | – |
| DVD-Audio | UDF with ISO 9660 | – | – | – |
| Video recording | – | UDF with a VAT | UDF | UDF |
| Data | UDF with ISO 9660 | UDF, or with ISO 9660 | UDF, or with ISO 9660 | UDF |

This table shows the state in 2001.

| Item | DVD-RAM | DVD-RW, restricted overwrite | DVD-R, incremental |
| --- | --- | --- | --- |
| Partition | Overwritable (access type 4) | Sparable | Write once, with a virtual partition |
| Sparing table | No | Yes, two copies for video recording | No |
| Virtual allocation table (VAT) | No | No | Yes |
| Free space | Table or bitmap | Bitmap | Not recorded |
| Packet | | 16 sectors | A multiple of 16 sectors |

- A packet starts at a sector number that is a multiple of 16. It thus agrees with the ECC blocks.
- The *sparing table* gives the new position of each bad packet.
- The *VAT* gives the sector of each virtual address. The recorder writes a new VAT when it adds data, so that a file entry can move on a disc that you write once.

| Virtual address | Use |
| --- | --- |
| 0 | File set |
| 1 | File entry of the root folder |
| 2 to 255 | File entries of `DVD_RTAV` and of its files |

A video recorder puts its files in the `DVD_RTAV` folder of the root folder. [dvd-vr.md](dvd-vr.md) describes the files. The recordings are real-time files: the file type in the ICB tag is 249. Other programs must not change this folder. The free space of DVD-RAM is then always a bitmap.

## 9 Sources

| Format | Standard |
| --- | --- |
| DVD-R | [ECMA-359](https://ecma-international.org/publications-and-standards/standards/ecma-359/) |
| DVD-RW | [ECMA-338](https://ecma-international.org/publications-and-standards/standards/ecma-338/) |
| DVD-R DL | [ECMA-382](https://ecma-international.org/publications-and-standards/standards/ecma-382/) |
| DVD-RW DL | [ECMA-384](https://ecma-international.org/publications-and-standards/standards/ecma-384/) |
| DVD+R | [ECMA-349](https://ecma-international.org/publications-and-standards/standards/ecma-349/) |
| DVD+R DL | [ECMA-364](https://ecma-international.org/publications-and-standards/standards/ecma-364/) |
| DVD+RW | [ECMA-337](https://ecma-international.org/publications-and-standards/standards/ecma-337/) |
| DVD+RW DL | [ECMA-374](https://ecma-international.org/publications-and-standards/standards/ecma-374/) |
| DVD-RAM | [ECMA-330](https://ecma-international.org/publications-and-standards/standards/ecma-330/) |
| File system | [ECMA TR/112, part 5](https://ecma-international.org/wp-content/uploads/ECMA_TR-112-5_1st_edition_december_2023.pdf): UDF 2.00, section 6.12 |

The versions, the laser pulses, the groove depth and the table of uses are from the [DVD Technical Guide](https://www.cdrinfo.com/d7/content/dvd-technical-guide) by the research department of Pioneer. The sectors in a track of the 2.6 GB disc are from ISO/IEC 16824, because the guide has a different number.
