# DVD: read-only disc

This document describes the pressed DVD: the disc, the sectors, the error correction, the channel code and the areas.

DeckCast wrote this document. It is not a book of the DVD Forum. The source is a free standard: see section 8.

## 1 Conventions

- "h" shows a hexadecimal number. Bit 0 is the least significant bit. Positions start at 0.
- Numbers of more than one byte have the most significant byte first.
- PSN is the physical sector number. LSN is the logical sector number that a computer uses. LSN = PSN − 30000h on layer 0.
- An *ECC block* has 16 sectors, which is 32 768 bytes of user data.

## 2 The disc

### 2.1 Types

| Type | Sides | Layers on a side | 120 mm | 80 mm | Common name |
| --- | --- | --- | --- | --- | --- |
| A | 1 | 1 | 4.7 GB | 1.46 GB | DVD-5 |
| B | 2 | 1 | 9.4 GB | 2.92 GB | DVD-10 |
| C | 1 | 2 | 8.5 GB | 2.66 GB | DVD-9 |
| D | 2 | 2 | 17.0 GB | 5.32 GB | DVD-18 |

1 GB is 10⁹ bytes.

### 2.2 Dimensions

| Property | Value |
| --- | --- |
| Outer diameter | 120.00 ± 0.30 mm, or 80.00 ± 0.30 mm |
| Centre hole | 15.00 mm, +0.15 / −0 |
| Thickness | 1.20 mm, +0.30 / −0.06 |
| Structure | Two substrates of 0.6 mm with adhesive between them |
| Clamping area | 22 mm to 33 mm |
| Mass, 120 mm | 13 g to 20 g |
| Distance between two layers | 55 ± 15 µm |

### 2.3 Track and optical properties

| Property | Single layer | Dual layer |
| --- | --- | --- |
| Track pitch | 0.74 ± 0.03 µm | the same |
| Channel bit length | 133.3 ± 1.4 nm | 146.7 ± 1.5 nm |
| Reference velocity | 3.49 ± 0.03 m/s | 3.84 ± 0.03 m/s |
| Reflectivity | 45 % to 85 % | 18 % to 30 % |
| Modulation I14 / I14H | 0.60 minimum | the same |
| Modulation I3 / I14 | 0.15 minimum | 0.20 minimum |
| Asymmetry | −0.05 to 0.15 | the same |
| Jitter | Less than 8 % | the same |

- The laser has a wavelength of 650 ± 5 nm. The numerical aperture is 0.60 ± 0.01.
- The channel bit rate is 26.15625 Mbit/s at 1× speed. The user data rate is approximately 11.08 Mbit/s.
- The birefringence is a maximum of 100 nm.

## 3 Data frame

One sector of user data becomes a data frame of 2064 bytes: 12 rows of 172 bytes.

| Pos | Len | Field | Contents |
| --- | --- | --- | --- |
| 0 | 4 | ID | Sector information and sector number |
| 4 | 2 | IED | Error detection for the ID |
| 6 | 6 | CPR_MAI | Copyright management. Not in this document |
| 12 | 2048 | Main data | |
| 2060 | 4 | EDC | Error detection for bytes 0 to 2059 |

### 3.1 ID

| Bits | Contents |
| --- | --- |
| 31 | Format: 0 = constant linear velocity |
| 30 | Tracking: 0 = pits |
| 29 | Reflectivity: 0 = more than 40 %, 1 = 40 % or less |
| 28 | Reserved |
| 27 and 26 | Area: 0 = data, 1 = lead-in, 2 = lead-out, 3 = middle |
| 25 | Data type: 0 = read-only |
| 24 | Layer: 0 or 1 |
| 23 to 0 | Physical sector number |

### 3.2 Error detection codes

- **IED**: a Reed-Solomon code over GF(2⁸) with the polynomial x⁸ + x⁴ + x³ + x² + 1. The generator is (x + 1)(x + α).
- **EDC**: a 32-bit CRC with the polynomial x³² + x³¹ + x⁴ + 1. The start value is 0, and the most significant bit is first.

### 3.3 Scrambler

Only the main data is scrambled. A 15-bit shift register makes the sequence. Its feedback is the exclusive-or of bits 14 and 10. Use bits 7 to 0 as the first scramble byte, then shift 8 times for each new byte.

Bits 7 to 4 of the sector number select the start value. All 16 sectors of an ECC block thus have the same start value.

| Bits 7 to 4 | Start | Bits 7 to 4 | Start |
| --- | --- | --- | --- |
| 0 | 0001h | 8 | 0010h |
| 1 | 5500h | 9 | 5000h |
| 2 | 0002h | 10 | 0020h |
| 3 | 2A00h | 11 | 2001h |
| 4 | 0004h | 12 | 0040h |
| 5 | 5400h | 13 | 4002h |
| 6 | 0008h | 14 | 0080h |
| 7 | 2800h | 15 | 0005h |

## 4 ECC block

16 data frames make 192 rows of 172 bytes. The first sector number of a block is a multiple of 16.

| Code | Calculation | Added bytes |
| --- | --- | --- |
| Outer parity (PO) | RS (208, 192) for each of the 172 columns | 16 rows |
| Inner parity (PI) | RS (182, 172) for each of the 208 rows | 10 columns |

- A block has 208 × 182 = 37 856 bytes.
- Calculate PO first, then PI.
- The PI code corrects 5 wrong bytes in a row. The PO code corrects 8 wrong bytes in a column, or 16 if it knows their positions.

**Recording frame:** the recorder puts one PO row after each 12 data rows. This gives 16 recording frames of 13 rows × 182 bytes = 2366 bytes.

## 5 Channel code

### 5.1 8-to-16 modulation

- Each byte becomes 16 channel bits. There are a minimum of 2 zeros and a maximum of 10 zeros between two ones.
- The encoder has 4 states. A main table and a substitution table give the code word and the next state. The substitution table is only for the byte values 0 to 87.
- The encoder selects between possible words to keep the low-frequency content small.
- ECMA-267, Annex G, has the tables.

### 5.2 Physical sector

A row of 182 bytes becomes two sync frames. A sync frame has a 32-bit sync code and 91 × 16 = 1456 channel bits, which is 1488 channel bits.

A physical sector has 13 rows of 2 sync frames: 38 688 channel bits. There are 8 sync codes, SY0 to SY7. Their sequence shows the position in the sector. Each sector starts with SY0.

## 6 Areas

### 6.1 Single layer

| PSN | Area |
| --- | --- |
| before 2F000h | Lead-in, zeros |
| 2F000h, 32 sectors | Reference code. The main data is ACh |
| 2F020h, 480 sectors | Buffer 1, zeros |
| 2F200h, 3072 sectors | Control data: 192 copies of one ECC block |
| 2FE00h, 512 sectors | Buffer 2, zeros |
| 30000h | Data area |
| after the data | Lead-out, zeros |

In the reference code, scramble only the first 160 bytes of main data of each ECC block.

The data area starts at a diameter of 48.0 mm (+0 / −0.4), and it ends at 116 mm or before. The lead-out ends at a minimum of 70 mm, even if the disc has less data.

### 6.2 Dual layer

| Type | Layer 1 |
| --- | --- |
| Parallel track path (PTP) | Each layer has its own lead-in and lead-out. The sector numbers of both layers start at 30000h |
| Opposite track path (OTP) | The laser goes outwards on layer 0 and inwards on layer 1. There is a middle area at the outer side of each layer. The lead-out is at the inner side of layer 1 |

On an OTP disc, the PSN of the first sector of layer 1 is the bit-inverted PSN of the last sector of layer 0. The LSN continues without a gap:

    PSN on layer 1 = 1000000h + LSN − (sectors on layer 0) − (last PSN on layer 0) − 1

Layer 1 cannot continue past the start of the data area on layer 0. Thus layer 0 has the same number of sectors as layer 1, or more. The layer change is at the end of an ECC block.

## 7 Control data

| Sector of the block | Contents |
| --- | --- |
| 0 | Physical format information |
| 1 | Manufacturing information |
| 2 to 15 | Content provider information |

**Physical format information:**

| Pos | Contents |
| --- | --- |
| 0 | Bits 7 to 4: book type. Bits 3 to 0: version |
| 1 | Bits 7 to 4: size, 0 = 120 mm, 1 = 80 mm. Bits 3 to 0: maximum rate, 0 = 2.52 Mbit/s, 1 = 5.04 Mbit/s, 2 = 10.08 Mbit/s |
| 2 | Bits 6 and 5: layers, 0 = one, 1 = two. Bit 4: 1 = OTP. Bits 3 to 0: layer type, bit 0 = read-only, bit 1 = recordable, bit 2 = rewritable |
| 3 | Bits 7 to 4: channel bit length, 0 = 0.133 µm, 1 = 0.147 µm. Bits 3 to 0: track pitch, 0 = 0.74 µm |
| 4 to 7 | The first PSN of the data area: 00030000h |
| 8 to 11 | The last PSN of the data area |
| 12 to 15 | The last PSN of layer 0 on an OTP disc, or 0 |
| 16 | Bit 7: 1 = the disc has a burst cutting area |

The *book type* tells a drive what the disc is:

| Value | Disc |
| --- | --- |
| 0 | DVD-ROM |
| 1 | DVD-RAM |
| 2 | DVD-R |
| 3 | DVD-RW |
| 9 | DVD+RW |
| Ah | DVD+R |
| Dh | DVD+RW dual layer |
| Eh | DVD+R dual layer |

The *burst cutting area* is a bar code near the centre. It gives each disc its own number.

## 8 Sources

- [ECMA-267](https://ecma-international.org/publications-and-standards/standards/ecma-267/), 3rd edition: 120 mm DVD read-only disc.
- [ECMA-268](https://ecma-international.org/publications-and-standards/standards/ecma-268/), 3rd edition: 80 mm DVD read-only disc.
- The book types of the recordable discs are from the standards in [dvd-recordable.md](dvd-recordable.md).
