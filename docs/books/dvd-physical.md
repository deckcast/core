# DVD: read-only disc

This document describes the pressed DVD: the disc, the sectors, the error correction, the channel code and the areas.

DeckCast wrote this document. It is not a book of the DVD Forum. The sources are free standards and a technical guide of Pioneer: see section 9.

## 1 Conventions

- "h" shows a hexadecimal number. Bit 0 is the least significant bit. Positions start at 0.
- Numbers of more than one byte have the most significant byte first.
- PSN is the physical sector number. LSN is the logical sector number that a computer uses. LSN = PSN − 30000h on layer 0.
- An *ECC block* has 16 sectors, which is 32 768 bytes of user data.

A recorder changes the user data in these steps. Sections 3 to 5 describe them.

![From user data to channel bits](images/dvd-data-chain.svg)

## 2 The disc

### 2.1 Types

![The four types of DVD](images/dvd-disc-types.svg)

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
| Tilt | 0.80° maximum in the radial direction, 0.30° maximum along the track |
| Radial movement of the track in one turn | 100 µm maximum, peak to peak |
| Vertical movement of the information layer | 0.3 mm maximum |

The tilt is the angle between the incident beam and the reflected beam.

### 2.3 Track and optical properties

| Property | Single layer | Dual layer |
| --- | --- | --- |
| Track pitch | 0.74 ± 0.03 µm, with an average of 0.74 ± 0.01 µm | the same |
| Channel bit length | 133.3 ± 1.4 nm | 146.7 ± 1.5 nm |
| Shortest pit (3 channel bits) | 0.40 µm | 0.44 µm |
| Reference velocity | 3.49 ± 0.03 m/s | 3.84 ± 0.03 m/s |
| Reflectivity | 45 % to 85 % | 18 % to 30 % |
| Modulation I14 / I14H | 0.60 minimum | the same |
| Modulation I3 / I14 | 0.15 minimum | 0.20 minimum |
| Asymmetry | −0.05 to 0.15 | the same |
| Jitter | Less than 8 % | the same |
| Rows with a wrong byte before correction | 280 maximum in 8 consecutive ECC blocks | the same |

- The laser has a wavelength of 650 ± 5 nm. The numerical aperture is 0.60 ± 0.01.
- The channel bit rate is 26.15625 Mbit/s at 1× speed. The user data rate is approximately 11.08 Mbit/s.
- The birefringence is a maximum of 100 nm.
- The player follows the track with the differential phase method. It compares the phases of the signals from the parts of the detector. The pits have a depth of approximately λ/4, which gives the strongest signal.

## 3 Data frame

![A data frame: 12 rows of 172 bytes](images/dvd-data-frame.svg)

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

**IED**: a Reed-Solomon code over GF(2⁸). α is a root of the polynomial x⁸ + x⁴ + x³ + x² + 1. *I*(x) has the four ID bytes as coefficients, with the first byte as the highest one.

```math
\mathrm{IED}(x) = I(x) \, x^2 \bmod (x + 1)(x + \alpha)
```

**EDC**: a 32-bit CRC. The start value is 0, and the most significant bit is first.

```math
G(x) = x^{32} + x^{31} + x^4 + 1
```

### 3.3 Scrambler

![The scrambler of a DVD](images/dvd-scrambler.svg)

The scrambler makes the data look random. This keeps the low-frequency content small. It also makes sure that adjacent tracks have different pits, because the player cannot follow the track correctly if they are the same.

Only the main data is scrambled. A 15-bit shift register makes the sequence. Its feedback is the exclusive-or of bits 14 and 10. Use bits 7 to 0 as the first scramble byte, then shift 8 times for each new byte.

Bits 7 to 4 of the sector number select the start value. All 16 sectors of an ECC block thus have the same start value, and the values repeat after 256 sectors. One turn of the disc has approximately 29 sectors at the inner side and 70 sectors at the outer side, so adjacent sectors have different values.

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

![An ECC block and its recording frames](images/dvd-ecc-block.svg)

16 data frames make 192 rows of 172 bytes. The first sector number of a block is a multiple of 16.

| Code | Calculation | Added bytes |
| --- | --- | --- |
| Outer parity (PO) | RS (208, 192) for each of the 172 columns | 16 rows |
| Inner parity (PI) | RS (182, 172) for each of the 208 rows | 10 columns |

- A block has 208 × 182 = 37 856 bytes.
- Calculate PO first, then PI. Their generators are:

  ```math
  G_{PO}(x) = \prod_{k=0}^{15} (x + \alpha^k) \qquad G_{PI}(x) = \prod_{k=0}^{9} (x + \alpha^k)
  ```

- The PI code corrects 5 wrong bytes in a row. The PO code corrects 8 wrong bytes in a column, or 16 if it knows their positions.
- The codes can thus repair a damaged length of approximately 6 mm on the track.

**Recording frame:** the recorder puts one PO row after each 12 data rows. This gives 16 recording frames of 13 rows × 182 bytes = 2366 bytes. Row *i* of the ECC block becomes row *m*:

```math
m = \begin{cases} i + \lfloor i / 12 \rfloor & i \le 191 \\ 13(i - 191) - 1 & i \ge 192 \end{cases}
```

## 5 Channel code

### 5.1 8-to-16 modulation

- Each byte becomes 16 channel bits. There are a minimum of 2 zeros and a maximum of 10 zeros between two ones.
- The encoder has 4 states. A main table and a substitution table give the code word and the next state. The substitution table is only for the byte values 0 to 87.
- The code word ends with a number of zeros. This number selects the possible next states:

| Zeros at the end | Next state | Zeros at the start of the next word |
| --- | --- | --- |
| 0 or 1 | 1 | 2 to 9 |
| 2 to 5 | 2 or 3 | State 2: 1 to 5. State 3: 0 to 5 |
| 6 to 9 | 4 | 0 or 1 |

- Two byte values can have the same word when one goes to state 2 and the other goes to state 3. The decoder uses the next word: in state 2, its bits 15 and 3 are both 0. In state 3, one or both of them are 1.
- A one in the code word changes the level of the signal from pit to land, or from land to pit (NRZI).
- The encoder keeps the low-frequency content small. It adds 1 for each high channel bit and subtracts 1 for each low channel bit. The sum must stay near 0. The encoder has three selections: the primary or the secondary sync code, the main or the substitution table for bytes 0 to 87, and state 1 or 4 for bytes 88 to 255.
- ECMA-267, Annex G, has the tables.

### 5.2 Physical sector

![A physical sector: 13 rows of two sync frames](images/dvd-physical-sector.svg)

A row of 182 bytes becomes two sync frames. A sync frame has a 32-bit sync code and 91 × 16 = 1456 channel bits, which is 1488 channel bits.

A physical sector has 13 rows of 2 sync frames: 38 688 channel bits.

There are 8 sync codes. Their sequence shows the position in the sector:

| Row | First frame | Second frame |
| --- | --- | --- |
| 0 | SY0 | SY5 |
| 1 to 4 | SY1, SY2, SY3, SY4 | SY5 |
| 5 to 8 | SY1, SY2, SY3, SY4 | SY6 |
| 9 to 12 | SY1, SY2, SY3, SY4 | SY7 |

The table gives the first 16 bits of each code. The last 16 bits are always 0011h. Each code has 13 zeros between two ones. The data has a maximum of 10, so the code cannot occur in the data.

| Code | States 1 and 2: primary | Secondary | States 3 and 4: primary | Secondary |
| --- | --- | --- | --- | --- |
| SY0 | 1244 | 1204 | 9204 | 9244 |
| SY1 | 0404 | 0444 | 8444 | 8404 |
| SY2 | 1004 | 1044 | 9044 | 9004 |
| SY3 | 0804 | 0844 | 8244 | 8204 |
| SY4 | 2004 | 2044 | 8844 | 8804 |
| SY5 | 2244 | 2204 | 8904 | 8104 |
| SY6 | 2484 | 2084 | 9084 | 8044 |
| SY7 | 2444 | 2404 | 8884 | 8084 |

## 6 Areas

### 6.1 Single layer

![The areas of a single-layer DVD](images/dvd-lead-in.svg)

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

The data area starts at a diameter of 48.0 mm (+0 / −0.4), and it ends at 116 mm or before.

| End of the data area | End of the lead-out |
| --- | --- |
| Less than 68 mm | 70 mm minimum |
| 68 mm to 115 mm | 2 mm after the data, minimum |
| 115 mm to 116 mm | 117 mm minimum |

These diameters are for a disc of 120 mm.

### 6.2 Dual layer

![The two track paths of a dual-layer DVD](images/dvd-track-paths.svg)

| Type | Layer 1 |
| --- | --- |
| Parallel track path (PTP) | Each layer has its own lead-in and lead-out. The sector numbers of both layers start at 30000h |
| Opposite track path (OTP) | The laser goes outwards on layer 0 and inwards on layer 1. There is a middle area at the outer side of each layer. The lead-out is at the inner side of layer 1 |

On an OTP disc, the PSN of the first sector of layer 1 is the bit-inverted PSN of the last sector of layer 0. The LSN continues without a gap:

```math
\mathrm{PSN}_1 = 2^{24} - 1 - \mathrm{PSN}_{last} + \mathrm{LSN} - N_0
```

PSN₁ is the sector number on layer 1. PSN with "last" is the last sector number on layer 0. *N*₀ is the number of sectors on layer 0.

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

The bytes after byte 16 are 0. The maximum rate in byte 1 tells the drive how slowly it can turn the disc. DVD-Video uses 10.08 Mbit/s.

## 8 Marks near the centre

### 8.1 Burst cutting area (BCA)

The BCA is a ring of dark radial lines between the diameters of 44.6 mm and 47.0 mm. A laser writes the lines after the disc is made. The BCA can give each disc its own number, or a series of discs can have the same data. It is optional, and only types A and C can have it.

| Part | Bytes |
| --- | --- |
| Preamble | Sync byte, 4 bytes of 00h |
| Data | 16 × *n* − 4 information bytes, with *n* from 1 to 12 |
| EDC | 4, with the polynomial of section 3.2 |
| ECC | 16: four Reed-Solomon codes of 4 bytes each, with interleave |
| Postamble | 4 bytes of 55h |

- A resync byte comes before each group of 4 bytes, and before and after the postamble.
- A 0 bit is the two channel bits 10. A 1 bit is 01. A line shows a channel bit of 1.
- A channel bit has a length of 8.89 µs when the disc turns 1440 times in a minute.

### 8.2 Source identification code (SID)

The SID is text that you can read without a lens. It shows the factory. It is optional.

| Code | Shows | Made by |
| --- | --- | --- |
| Mastering code | The laser recorder that made the master | The laser recorder, on the side with the pits |
| Mould code | The mould that made the substrate | A mark in the mould, on the other side |

Each code has the letters or the logo of IFPI and then 4 characters. The height is a minimum of 0.5 mm. The codes are at a radius of 22.5 mm or less.

## 9 Sources

- [ECMA-267](https://ecma-international.org/publications-and-standards/standards/ecma-267/), 3rd edition: 120 mm DVD read-only disc. The Internet Archive has [a copy](https://archive.org/details/Ecma267).
- [ECMA-268](https://ecma-international.org/publications-and-standards/standards/ecma-268/), 3rd edition: 80 mm DVD read-only disc.
- [DVD Technical Guide](https://www.cdrinfo.com/d7/content/dvd-technical-guide) by the research department of Pioneer: the tracking method, the reason for the scrambler and the length of a burst that the codes can repair.
- The book types of the recordable discs are from the standards in [dvd-recordable.md](dvd-recordable.md).
