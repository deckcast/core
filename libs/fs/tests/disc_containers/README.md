# Disc container test vectors (clean room, dirty side)

Synthetic BlindWrite and WinOnCD images for testing a clean-room image reader, and the
scripts that make and check them. All scripts were written from `../disc-containers-format.md`
only. No real image file was used.

This folder holds a copy of the vectors and `expected.json`. The scripts (`make_vectors.py`, `check_vectors.py`)
and the format description are in the project files (`dub/clean-room/`); `disc_containers_test.cpp` checks the same
tracks and probes.

Important: the vectors test the **model** in the format description. They do not prove that
the model is correct for real files. Section 2 of the description gives the limits.

| File | What it is |
|---|---|
| `make_vectors.py` | generator. Run `python3 -I make_vectors.py <folder>` |
| `check_vectors.py` | reader written from the description. Run `python3 -I check_vectors.py <folder>` |
| `expected.json` | for each vector: the files and their SHA-256, the expected tracks, and probes |
| `c2d_v1.c2d` | WinOnCD, 2 tracks |
| `c2d_v2_compressed.c2d` | WinOnCD, compression flag set |
| `bw6.b6t`, `bw6.b6i`, `bw6-01.b6i` | BlindWrite 6, 2 sessions, 2 data files |
| `bw5.b5t`, `bw5.b5i` | BlindWrite 5, 1 session, cooked sectors |

## The vectors

**c2d_v1** (section 4): header with the `Adaptec CeQuadrat VirtualCD File` signature, 4 track
blocks at offset 256, sector data at offset 512, 2352-byte sectors.

| Block | Track | Index | LBA | Content |
|---|---|---|---|---|
| 1 | 1 | 1 | 0 to 9 | Mode 1 data |
| 2 | 2 | 0 | 10 to 14 | audio, fill 0x40 (stored pregap) |
| 3 | 2 | 1 | 15 to 20 | audio, fill 0x44 |
| 4 | 2 | 2 | 21 to 26 | audio, fill 0x44 |

Expected: track 2 starts at LBA 15, length 12 (index 1 and index 2 added), stored pregap 5.

**c2d_v2_compressed**: the same image, with the compression flag (+41) set in block 1. Expected:
the reader stops with a clear message.

**bw6_v1** (section 3): BlindWrite 6 descriptor and two data files. Names are UTF-16LE with the
length in characters, and full Windows paths. One name is in upper case (`BW6-01.B6I`), to test
the case-insensitive match.

| Data block | File | File offset | LBA | Sector size | Content |
|---|---|---|---|---|---|
| 1 | `bw6.b6i` | 0 | 0 to 19 | 2448 | track 1, Mode 1, with Q sub-channel |
| 2 | `bw6-01.b6i` | 0 | 20 to 37 | 2352 | tracks 2 (fill 0x22) and 3 (fill 0x33), audio |
| 3 | `bw6-01.b6i` | 42 336 | 11288 to 11449 | 2352 | session 2: track 4, Mode 1, 150 pregap sectors stored |

Session 1: LBA −150 to 38, tracks 1 to 3, six entries (A0, A1, A2, then three tracks).
Session 2: LBA 11288 to 11450, track 4, four entries.

**bw5_v1**: BlindWrite 5 descriptor with an ASCII name and a block with byte length 0. The
reader must find the sector size (2048) from the data file. The ASCII name form is not
confirmed on real files.

## Sector content

- Data sectors (2352 bytes): sync pattern, BCD header (absolute time of LBA + 150, mode 1),
  2048 bytes of the value (LBA mod 200) + 1, then 288 zero bytes. **EDC and ECC are zero.**
  Do not use these vectors to test EDC or ECC.
- Cooked data sectors (2048 bytes): 2048 bytes of the value (LBA mod 200) + 1.
- Audio sectors: 2352 bytes of one fill value.
- Sub-channel (bw6_v1, track 1): 96 bytes, raw interleaved form. Q (bit 6) has a mode 1
  position: control 4, ADR 1, track 1, index 1, relative and absolute time in BCD, and the
  inverted CRC-16/CCITT. P and R to W are zero.

## Probes

Each probe in `expected.json` gives an LBA, the data file and byte offset where its sector must
be, the first 20 bytes of the sector, and for a sub-channel sector the 12-byte Q channel.

## Results

`check_vectors.py` on the generated folder, 2026-12-14: all four vectors ok.

## No vectors for PDI, GI, CIF, VC4, P01, PXI

The format description has no layout for these containers. A vector would only test a layout
that we invented.
