# Beige: Photo CD

This document describes the Kodak Photo CD: the files, the Image Pac, the compression and the colour.

DeckCast wrote this document. It is not the Beige Book of Kodak and Philips. The sources are in section 9.

## 1 Conventions

- "h" shows a hexadecimal number. Positions start at 0.
- Numbers have the most significant byte first.
- A *sector* is 2048 bytes of a file.
- A size is width × height, as the disc stores the picture (landscape).
- Y is luma. C1 is the blue difference, and C2 is the red difference.
- A date is the number of seconds from 1970-01-01, 00:00 UTC.

## 2 The disc

- A Photo CD is a CD-ROM XA disc with mode 2 form 1 sectors. It is also a CD-i Bridge disc, and it has a CD-i program in the directory `CDI`.
- The file system is ISO 9660. The system identifier is `CD-RTOS CD-BRIDGE`.
- A photo laboratory can add pictures in more sessions. A reader uses the file system of the last session.
- A disc has approximately 100 pictures at the 16Base resolution.

| File in `PHOTO_CD` | Contents |
| --- | --- |
| `INFO.PCD` | Information about the disc |
| `OVERVIEW.PCD` | A small copy of each picture |
| `STARTUP.PCD` | A picture for the start of the player (optional) |
| `PLAYLIST.PCD` | Play sequences (optional) |
| `EXTPLAY.PCD` | Play sequences with ADPCM audio (optional) |
| `IMAGES/IMGnnnn.PCD` | One picture in each file |
| `IPE/IMGnnnn/64BASE/` | More resolution for a Pro Photo CD (optional) |
| `RIGHTS/` | Copyright texts (optional) |

## 3 INFO.PCD

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `PHOTO_CD` |
| 8 | 2 | Version: major, minor |
| 10 | 12 | Disc serial number, ASCII |
| 22 | 4 | Creation date |
| 26 | 4 | Modification date |
| 30 | 2 | The number of pictures |
| 32 | 1 | Interleave. Bits 7 to 4: audio sectors in a group. Bits 3 to 0: picture sectors in a group. 01h = pictures only. 00h = not the same for all pictures |
| 33 | 1 | Resolution. Bits 7 to 4: the highest on the disc. Bits 3 to 0: the lowest. 0 = Base, 1 = 4Base, 2 = 16Base |
| 34 | 3 | The start of the outermost lead-out, BCD |
| 37 | 1 | The number of sessions |
| 38 | 68 × *s* | Session descriptors |
| then | 6 × *n* | Picture descriptors |

**Session descriptor:**

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | The number of pictures in the session |
| 2 | 3 | The start of the first audio track, BCD, or 0 |
| 5 | 3 | The start of the lead-out, BCD |
| 8 | 8 | Recorder manufacturer |
| 16 | 16 | Recorder type |
| 32 | 4 | Firmware version |
| 36 | 8 | Firmware date, `MM/DD/YY` |
| 44 | 20 | Recorder serial number |
| 64 | 4 | Date of the session |

**Picture descriptor:** the first sector of the file on the disc (4 bytes), the attribute byte (section 5.3) and one byte that was 1 on the disc that we analysed.

## 4 OVERVIEW.PCD

| Position | Contents |
| --- | --- |
| Byte 0, length 7 | `PCD_OPA` |
| Byte 7, length 2 | Version |
| Byte 10, length 2 | The number of pictures *n* |
| Byte 12, length *n* | One byte for each picture. Bits 0 and 1 = rotation |
| Sectors 1 to 4 | Data for simple players (section 5.2) |
| Sector 5 + 18 × *i* | Picture *i*: 192 × 128, 18 sectors |

## 5 The Image Pac

![The resolutions of an Image Pac, to scale](images/photo-cd-resolutions.svg)

### 5.1 Layout

![The sectors of an Image Pac](images/photo-cd-image-pac.svg)

| Sector | Contents |
| --- | --- |
| 0, 3, 22, 95, 384 | Picture attributes for simple players |
| 1 | Picture information (section 5.4). The attributes start at byte E00h of the file |
| 4 to 21 | Base/16: 192 × 128 |
| 23 to 94 | Base/4: 384 × 256 |
| 96 to 383 | Base: 768 × 512 |
| 385 to 387 | 4Base: line pointers |
| 388 | 4Base: Huffman table |
| 389 and more | 4Base: differences |
| *E* | Picture attributes for simple players. *E* is the "4Base end sector" of the attributes |
| *E* + 1 to *E* + 11 | 16Base: line pointers |
| *E* + 12, *E* + 13 | 16Base: three Huffman tables |
| *E* + 14 and more | 16Base: differences |

A file with only the Base resolution has 384 sectors.

### 5.2 Sectors for simple players

A simple player cannot read ISO 9660. It uses *microcontroller readable sectors* (MRS), in which each byte is there four times.

1. Bytes 0 to 31 are FFh.
2. Then each logical byte follows four times. The remaining bytes are zero.

| Logical byte | Contents |
| --- | --- |
| 0 | Exclusive-or of all bytes from byte 4 |
| 1 | 0 |
| 2, 3 | Sum of all bytes from byte 4, modulo 65 536 |
| 4 | Type: 0 = empty, 1 = disc description, 2 = picture pointers, 4 = overview, 5 = attributes, 6 = line pointers |
| 5 | Sequence number |
| 6, 7 | The number of data bytes, 496 maximum |
| 8 and more | Data |

### 5.3 Attributes

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | 0 |
| 2 | 1 | Attribute byte |
| 3 | 2 | 4Base end sector |
| 5 | 2 | 16Base end sector: the length of the file |
| 7 | 2 | End sector of the extension |
| 9 | 1 | Interleave: 1 = only picture data |

| Bits of the attribute byte | Contents |
| --- | --- |
| 0 and 1 | Rotation (section 6.4) |
| 2 and 3 | The highest resolution: 0 = Base, 1 = 4Base, 2 = 16Base |
| 4 | 1 = the picture has a 64Base extension |
| 5 and 6 | The class of the Huffman tables. A reader can ignore it |

### 5.4 Picture information

Positions are from byte 800h of the file.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 7 | `PCD_IPI` |
| 7 | 2 | Version |
| 9 | 2 | Software version |
| 11 | 2 | Magnification, BCD |
| 13 | 4 | Scan date |
| 17 | 4 | Modification date |
| 21 | 1 | Medium: 0 = colour negative, 1 = colour slide, 2 = colour print, 3 = thermal print, 4 to 6 = the same for black and white, 7 = internegative, 8 = synthetic |
| 22 | 20 | Product type |
| 42 | 20 | Scanner manufacturer |
| 62 | 16 | Scanner type |
| 78 | 4 | Scanner firmware version |
| 82 | 8 | Scanner firmware date |
| 90 | 20 | Scanner serial number |
| 110 | 2 | Scanner pixel size in µm, BCD |
| 112 | 20 | Workstation manufacturer |
| 132 | 1 | Character set of the next two fields |
| 133 | 32 | Escape sequence |
| 165 | 60 | Photo laboratory |
| 225 | 106 | Colour balance data of Kodak, if it starts with `SBA` |
| 331 | 1 | 1 = copyright limits apply. FFh = not given |
| 332 | 12 | The file name of the copyright text |

FFh in all bytes of a field means "not given".

## 6 Picture data

### 6.1 Base and lower

For each pair of lines, the file has: the first luma line, the second luma line, the C1 line and the C2 line. The chroma lines have half the width. A sample has one byte. There is no compression.

### 6.2 4Base and 16Base

| Level | Luma | Chroma |
| --- | --- | --- |
| 4Base | 1536 × 1024 | From Base: 384 × 256 |
| 16Base | 3072 × 2048 | 1536 × 1024 |

These levels hold only differences. To rebuild a level:

1. Interpolate the lower level to two times its width and height.
2. Add the difference to each sample.
3. Limit the result to 0 to 255.

For the 16Base chroma, interpolate the Base chroma two times, and then add the differences.

**Interpolation:** the new sample (2*x*, 2*y*) is a copy of the sample (*x*, *y*). A sample between two samples is (a + b + 1) / 2. A sample between four samples is (a + b + c + d + 2) / 4. Round down. At the right and lower edges, use the last sample again.

**Huffman table:** one byte with the number of entries minus 1, then 4 bytes for each entry:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 1 | The length of the code minus 1 |
| 1 | 2 | The code, from the most significant bit |
| 3 | 1 | The difference, −128 to 127 |

16Base has three tables: luma, C1 and C2.

**Lines:** each line has these parts, most significant bit first. Lines are not aligned to bytes.

1. Synchronisation: 23 ones, then a zero.
2. Header, 16 bits. Bits 15 and 14: 0 = luma, 2 = C1, 3 = C2. Bits 13 to 1: the luma line number. Bit 0: 0.
3. One code for each sample.

After the last line, there is one more header with a line number equal to the picture height.

After an error, search for the next synchronisation pattern.

### 6.3 Line pointers

The line pointers give the sector of each fourth line (4Base) or each second line (16Base). They help a player that shows only a part of the picture. A reader can ignore them.

### 6.4 Rotation

| Value | To show the picture correctly |
| --- | --- |
| 0 | Do nothing |
| 1 | Turn it 90° counter-clockwise |
| 2 | Turn it 180° |
| 3 | Turn it 90° clockwise |

### 6.5 64Base

64Base has 6144 × 4096 luma samples. It is in separate files, in the same way as the 16Base differences: `INFO.IC` describes the layers, and `.ICR` files have the lines. We did not test this level with a real disc.

## 7 Colour (PhotoYCC)

### 7.1 From light to code

The primary colours and the white point are those of ITU-R BT.709. 1.0 is a white surface. Values up to approximately 2.0 are permitted.

1. For *v* ≥ 0.018: *v*′ = 1.099 *v*^0.45 − 0.099. For small values: *v*′ = 4.5 *v*. For negative values, use the same curve with a negative sign.
2. Y′ = 0.299 R′ + 0.587 G′ + 0.114 B′. C1′ = B′ − Y′. C2′ = R′ − Y′.
3. The 8-bit codes are:

   ```math
   \begin{aligned}
   Y &= \frac{255}{1.402} \times Y' \\
   C_1 &= 111.40 \times C_1' + 156 \\
   C_2 &= 135.64 \times C_2' + 137
   \end{aligned}
   ```

Grey has C1 = 156 and C2 = 137. White has Y = 182.

### 7.2 From code to display

```math
\begin{aligned}
L &= 1.3584 \times Y & \mathrm{red} &= L + B \\
A &= 2.2179 \times (C_1 - 156) & \mathrm{green} &= L - 0.194 \times A - 0.509 \times B \\
B &= 1.8215 \times (C_2 - 137) & \mathrm{blue} &= L + A
\end{aligned}
```

White then has the value 247. Light parts can go up to 347. If you cut them at 255, the picture loses detail in the light parts. A curve that compresses them gives a better result.

## 8 Disc types

| Type | Contents |
| --- | --- |
| Master | Pictures up to 16Base |
| Pro | Pictures up to 64Base, approximately 25 on a disc |
| Portfolio | Pictures up to Base, with audio and play sequences |
| Catalog | Many pictures of low resolution |

Kodak Picture CD is a different product. It has JPEG files.

## 9 Sources

- [System Description Photo CD](https://archive.org/details/system-description-photo-cd), Kodak and Philips, January 1992.
- [PhotoYCC Color Encoding and Compression Schemes](http://scarse.sourceforge.net/docs/kodak/pcd-045.pdf), Kodak PCD045, May 1994.
- DeckCast's own analysis of the files of a Kodak sample disc.
- The Photo CD reader in the `dc_fs` library of DeckCast.
