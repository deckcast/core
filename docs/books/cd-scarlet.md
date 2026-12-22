# Scarlet: Super Audio CD

This document describes the high-density layer of a Super Audio CD (SACD): the disc, the tables of contents, the text and the audio sectors.

DeckCast wrote this document. It is not the Scarlet Book of Philips and Sony. The sources are in section 11.

A commercial SACD is encrypted. This document describes only the structure of the data without encryption. It gives no information about the copy protection.

## 1 Conventions

- A *sector* has 2048 bytes. The LSN is the logical sector number, from 0.
- Numbers have the most significant byte first. Positions start at 0.
- A *frame* is 1/75 s. At the sample rate of 2 822 400 Hz, a frame has 4704 bytes for each channel.
- A *time code* has three binary bytes: minutes, seconds, frames. It is not BCD. The maximum is 255:59:74.
- "Reserved" bytes are zero.

## 2 The disc

### 2.1 Disc types

![The three types of Super Audio CD](images/sacd-disc-types.svg)

| Type | Structure | Capacity of the high-density layers |
| --- | --- | --- |
| Single layer | One high-density layer | 4.7 GB |
| Dual layer | Two high-density layers | 8.5 GB |
| Hybrid | One high-density layer and one CD layer | 4.7 GB |

- The laser for the high-density layer has a wavelength of 650 nm. The laser for the CD layer has a wavelength of 780 nm.
- The high-density layer has a channel bit length of 133.3 nm, or 146.7 nm on a dual-layer disc. The physical sectors are the same as for a DVD: see [dvd-physical.md](dvd-physical.md).
- The high-density layer of a hybrid disc lets the 780 nm light through. A CD player reads the CD layer behind it.

### 2.2 Layout

![The layout of a Super Audio CD](images/sacd-layout.svg)

| LSN | Contents |
| --- | --- |
| 0 to 399 | File system (optional) |
| 400 to 509 | Copy protection data. Not in this document |
| 510 to 519 | Master TOC |
| 520 to 529 | Copy of the master TOC |
| 530 to 539 | Copy of the master TOC |
| 540 | Copy protection data from version 2.0. Not in this document |
| 541 to 543 | Reserved |
| 544 and more | 2-channel area, then multichannel area |

- A disc has a minimum of one area. From version 2.0, the 2-channel area is mandatory.
- Each area has: area TOC 1, the audio sectors, and area TOC 2. TOC 2 is a copy of TOC 1.
- Always use the addresses in the master TOC to find an area.

### 2.3 Image files

| Stored sector | Position of the 2048 bytes |
| --- | --- |
| 2048 bytes | 0 |
| 2064 bytes (with the DVD sector header) | 12 |

To identify the format, look for `SACDMTOC` in sector 510.

## 3 Master TOC

| Sector | Starts with | Contents |
| --- | --- | --- |
| 0 | `SACDMTOC` | Disc information |
| 1 to 8 | `SACDText` | Disc text: one sector for each language |
| 9 | `SACD_Man` | Manufacturer data |

All ten sectors are mandatory. An unused text sector has only its first 8 bytes.

### 3.1 Disc information

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACDMTOC` |
| 8 | 2 | Version: major, minor. 1 and 20 for version 1.2 |
| 16 | 2 | The number of discs in the album |
| 18 | 2 | The number of this disc |
| 24 | 16 | Album catalogue number |
| 40 | 4 × 4 | Album genres |
| 64 | 4 | 2-channel area: LSN of TOC 1. 0 = no area |
| 68 | 4 | 2-channel area: LSN of TOC 2 |
| 72 | 4 | Multichannel area: LSN of TOC 1. 0 = no area |
| 76 | 4 | Multichannel area: LSN of TOC 2 |
| 80 | 1 | Bit 7 = 1: hybrid disc |
| 84 | 2 | 2-channel area: the length of the TOC in sectors |
| 86 | 2 | Multichannel area: the length of the TOC in sectors |
| 88 | 16 | Disc catalogue number |
| 104 | 4 × 4 | Disc genres |
| 120 | 2 | Year |
| 122 | 1 | Month |
| 123 | 1 | Day |
| 128 | 1 | The number of languages, 0 to 8 |
| 136 | 8 × 4 | Languages |

Positions that are not in the table are reserved or are for features after version 1.3.

**Language:** a two-letter ISO 639 code, a character set byte and a reserved byte.

| Character set | Meaning |
| --- | --- |
| 1 | ISO 646 (ASCII) |
| 2 | ISO 8859-1 |
| 3 | Music Shift-JIS |
| 4 | KS C 5601 (Korean) |
| 5 | GB 2312 (Chinese) |
| 6 | Big5 (Chinese) |
| 7 | ISO 8859-1 with escape sequences |

**Genre:** a table number (0 = not used, 1 = general, 2 = Japanese), a reserved byte and an index of two bytes. The general table has the indexes 1 to 29, for example 5 = classical, 14 = jazz, 20 = pop and 23 = rock.

### 3.2 Disc text

16 positions of 2 bytes start at byte 16. Each one gives the position of a string from the start of the sector. 0 = no string. A string ends with a zero byte.

| First position | Strings |
| --- | --- |
| 16 | Album: title, artist, publisher, copyright |
| 24 | Album, phonetic: the same four strings |
| 32 | Disc: title, artist, publisher, copyright |
| 40 | Disc, phonetic: the same four strings |

A phonetic string shows how to read a name, for example a Japanese name.

## 4 Area TOC

The parts are in this order:

| Part | Sectors | Necessary |
| --- | --- | --- |
| Area information | 1 | Yes |
| Track list 1 | 1 | Yes |
| Track list 2 | 1 | Yes |
| ISRC and genre list | 2 | Yes |
| Access list | 32 | Only for DST audio |
| Track text | 32 maximum | No |
| Index list | 10 maximum | No |
| Web link list | 4 maximum | No |

A reader must find the parts from the pointers or from their first 8 bytes. Some image files have a different order.

### 4.1 Area information

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `TWOCHTOC` or `MULCHTOC` |
| 8 | 2 | Version |
| 10 | 2 | The length of the area TOC in sectors |
| 16 | 4 | Maximum byte rate (section 6.4) |
| 20 | 1 | Sample rate: 4 = 2 822 400 Hz |
| 21 | 1 | Frame format: 0 = DST, 2 = DSD, 3 frames in 14 sectors, 3 = DSD, 3 frames in 16 sectors |
| 32 | 1 | The number of channels: 2, 5 or 6 |
| 33 | 1 | Loudspeakers: 0 = stereo, 3 = 5 channels, 4 = 5.1 channels |
| 34 | 1 | The maximum number of available channels |
| 35 | 1 | Channels that are not available in any track |
| 48 | 1 | Copy management. Not in this document |
| 64 | 3 | Total play time |
| 68 | 1 | Track offset: the number of tracks on the previous discs |
| 69 | 1 | The number of tracks, 1 to 255 |
| 72 | 4 | The first audio sector |
| 76 | 4 | The last audio sector |
| 80 | 1 | The number of languages |
| 88 | 10 × 4 | Languages |
| 128 | 2 | Pointer: track text |
| 130 | 2 | Pointer: index list |
| 132 | 2 | Pointer: access list |
| 134 | 2 | Pointer: web link list |
| 144 | 2 | The position of the area description |
| 146 | 2 | The position of the area copyright |
| 148 | 2 | The position of the phonetic area description |
| 150 | 2 | The position of the phonetic area copyright |

- A pointer is a number of sectors from the start of the area TOC. 0 = no list.
- Positions 144 to 151 are for the first language. More languages continue with 8 bytes each.

### 4.2 Track list 1: sectors

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACDTRL1` |
| 8 + 4 × *i* | 4 | The first sector of track *i* + 1 |
| 1028 + 4 × *i* | 4 | The number of sectors of track *i* + 1 |

### 4.3 Track list 2: times

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACDTRL2` |
| 8 + 4 × *i* | 3 | The start time of track *i* + 1 in the area |
| 11 + 4 × *i* | 1 | Bits 7 to 5: the use of channel 4. 0 = low-frequency effects |
| 1028 + 4 × *i* | 3 | The length of track *i* + 1 |
| 1031 + 4 × *i* | 1 | Flags |

| Flag bit | Meaning of 1 |
| --- | --- |
| 7 | The track has more than one index |
| 6 | Channel 4 is silent (6 channels) |
| 5 | Channel 3 is silent |
| 4 | The two surround channels are silent |
| 3 | Channels 1 and 2 are silent. This is not permitted |

- A track is a minimum of 1 s long. Tracks do not overlap.
- The time between two tracks is a pause. It has audio data too.

### 4.4 ISRC and genre list

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACD_IGL` |
| 8 + 12 × *i* | 12 | The ISRC of track *i* + 1, or zeros |
| 3072 + 4 × *i* | 4 | The genre of track *i* + 1 |

### 4.5 Access list

DST frames do not have a constant size. This list helps a player to find a time.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACD_ACC` |
| 8 | 2 | The number of entries *n*, 6550 maximum |
| 10 | 1 | The step *s* in frames: a multiple of 10, from 10 to 180 |
| 16 | 5 × *n* | The main list |
| 32 768 | 27 × *m* | The detailed lists |

```math
n = 1 + \left\lfloor \frac{\mathrm{total\ frames} - 1}{s} \right\rfloor
```

A main list entry has 2 bytes and then a 3-byte sector number. This is the sector where frame *N* × *s* starts.

- If bit 15 of the first 2 bytes is 1, the other 15 bits give the position of a detailed list, from byte 32 768. A detailed list has 9 sector numbers of 3 bytes, for the frames at each *s* / 10.
- If bit 15 is 0, the other bits are a margin. Interpolate between this entry and the next entry, then subtract the margin. The result is always at or before the correct sector.
- The last entry always has a margin.

### 4.6 Track text

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACDTTxt` |
| 8 | 2 × tracks × languages | The position of the text of each track. All tracks of the first language are first. 0 = no text |
| 4096 | | The texts |

A position is a number of bytes from the start of the track text. A text has one byte with the number of items (1 to 10), three reserved bytes, and then the items. An item has a type byte, a byte with the value 20h and a string that ends with a zero byte. More zero bytes can follow.

| Type | Item |
| --- | --- |
| 01h | Title |
| 02h | Performer |
| 03h | Songwriter |
| 04h | Composer |
| 05h | Arranger |
| 06h | Message |
| 07h | Extra message |
| 81h to 87h | The same, phonetic |

- Items are in the order of their types.
- Some programs write one sector that starts with `SACDTTxt` for each language. A reader must accept both structures.

### 4.7 Index list

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 8 | `SACD_Ind` |
| 8 + 2 × *i* | 2 | The position of the indexes of track *i* + 1, or 0 |
| 524 | | The indexes: one byte with their number (1 to 254), then a time code for each |

The time codes are from the start of the area. The first time code is index 2, because index 1 is the start of the track.

### 4.8 Web link list

The structure is the same as for the index list, but it starts with `SACD_WLL` and has strings.

## 5 Files

The file system is optional. It is UDF 1.02, ISO 9660 or both. The files point to the sectors that sections 2 to 4 describe.

| File | Contents |
| --- | --- |
| `MASTER1.TOC` to `MASTER3.TOC` | The three master TOCs |
| `2C_AUDIO/2C_AREA1.TOC`, `2C_AREA2.TOC` | The TOCs of the 2-channel area |
| `2C_AUDIO/2C_TAREA.2CH` | All audio sectors of the area |
| `2C_AUDIO/TRACKnnn.2CH` | One track |
| `MC_AUDIO/…` | The same for the multichannel area, with `MC_` and `.MCH` |

## 6 Audio sectors

### 6.1 Structure

| Part | Contents |
| --- | --- |
| Header, 1 byte | Bits 7 to 5: the number of packets *P*. Bits 4 to 2: the number of frame starts *F*. Bit 1: 0. Bit 0: 1 = DST |
| *P* × 2 bytes | Packet information |
| *F* × 3 or 4 bytes | Frame information |
| Packets | The data, without gaps. Zeros fill the sector |

**Packet information:**

| Bits | Contents |
| --- | --- |
| 15 | 1 = a frame starts in this packet |
| 14 | 0 |
| 13 to 11 | 2 = audio, 3 = supplementary data, 7 = padding |
| 10 to 0 | The length of the packet, 1 to 2045 |

**Frame information:** the time code of the frame in the area. For DST, one more byte follows:

| Bits | Contents |
| --- | --- |
| 7, 1 and 0 | The number of channels: 000 = 2, 001 = 5, 010 = 6 |
| 6 to 2 | The number of sectors that the frame uses, 1 to 16 |

### 6.2 Frames

A frame starts in a packet with bit 15 = 1. It continues in the next audio packets until a new frame starts. The packets can be in different sectors.

To read a track correctly, collect all the frames with a time code from the start of the track to its end. Track list 1 only tells you where to start.

### 6.3 DSD without compression

- A frame has 4704 bytes for each channel. The bytes of the channels alternate. The first sample is in bit 7.
- Channel order: left, right, centre, low-frequency effects (only with 6 channels), left surround, right surround.
- There are two fixed structures:

| Structure | Audio bytes in each sector | Bytes for the headers and supplementary data |
| --- | --- | --- |
| 3 stereo frames in 14 sectors | 2016 | 32 |
| 3 stereo frames in 16 sectors | 1764 | 284 |

The supplementary data comes before the audio in each sector. A multichannel area always uses DST.

### 6.4 Maximum byte rate

| Audio | Maximum byte rate field |
| --- | --- |
| DSD, 3 in 14 | 716 800 |
| DSD, 3 in 16 | 819 200 |
| DST, 2 channels | 839 680 maximum |
| DST, 5 or 6 channels | 1 873 920 maximum |

For DST, calculate the average of each group of 15 frames, and use the highest value.

## 7 DST

DST is a lossless compression of DSD. It is a part of the MPEG-4 audio standard, ISO/IEC 14496-3. Each frame is independent. If the first bit of a frame is 0, the frame has DSD without compression.

## 8 Version 2.0

Version 2.0 adds these optional parts. Older players ignore them.

- A second pair of area TOCs with bonus tracks, which are a maximum of 20 % of the play time
- Play lists
- Pictures and text in the supplementary data
- An extension area

This document does not describe them in detail.

## 9 Rules for a writer

1. Write version 1.20 if you do not use parts of version 2.0.
2. Write all three master TOCs and both area TOCs.
3. Make the length in the area TOC equal to the length in the master TOC.
4. Write both track lists.
5. For DST, write the access list. For DSD, do not write it.
6. Start the first area at sector 544.

## 10 Differences between programs

Free programs and the specification do not agree about these points. A reader must accept both.

| Subject | Specification | Seen in images |
| --- | --- | --- |
| Order of the parts | Section 4 | Track text first |
| Track text | One structure for all languages, with the texts from byte 4096 | One sector for each language |
| Maximum byte rate, DSD | 716 800 or 819 200 | 705 600: the rate of the audio only |

## 11 Sources

- [Super Audio CD System Description, parts 1 and 2](https://archive.org/details/super-audio-cd-system-description), Philips and Sony. We did not use part 3 (copy protection).
- [sacd-spec](https://github.com/aclater/sacd-spec): an open description from the analysis of images.
- The `dc_sacd` and `dc_fs` libraries of DeckCast.
