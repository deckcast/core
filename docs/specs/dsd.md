# DSD audio

This document is a plan. It gives the parts of core that read, write and convert DSD audio (Direct Stream Digital, the 1-bit audio of SACD). DeckCast Dub uses them first. Floor, Label, Keep and the players can also use them.

The rules for SACD discs come from the clean-room study `deckcast/dub-re-psa` (an SACD authoring tool). Its `MECHANICS.md` file has the rules and their sources. Use that file as the specification. Do not copy code from it.

## 1 Who uses what

| Part | Dub | Other programs |
| --- | --- | --- |
| DSF and DSDIFF files (section 2) | Create from DSD masters, Copy to DSD files | Label: tags. Keep: store DSD files. Players: play DSD files |
| DSD to PCM (section 3) | Audio CD and the CD layer from DSD, FLAC from SACD | Floor and the players: play DSD files on any output |
| DoP (section 4) | Preview on a DAC | Players: bit-exact DSD on a DAC |
| PCM to DSD (section 5) | DSD files from PCM masters, DSD edits | Mastering (`docs/specs/hi-res-mastering.md`) |
| SACD images (section 6) | Copy and Explore an SACD ISO | Keep: catalogue SACD images |

## 2 DSF and DSDIFF files

`dc_formats` reads and writes the two DSD file formats:

- **DSF** (Sony): little-endian chunks `DSD `, `fmt ` and `data`. The data is in blocks of 4096 bytes for each channel, and the first sample is the low bit of each byte. An ID3v2 tag can follow the data. `dc_tags` reads and writes it.
- **DSDIFF** (`.dff`, Philips): big-endian chunks in a `FRM8` form of type `DSD `: `FVER`, `PROP` (`FS  `, `CHNL`, `CMPR`) and `DSD ` or `DST `. The channels are interleaved byte by byte, and the first sample is the high bit of each byte.

Rates: DSD64 (2.8224 MHz), DSD128, DSD256 and DSD512, and the 48 kHz family (3.072 MHz and its multiples). Channels: 1 to 6.

In memory, `DsdAudio` holds each channel as bytes with the first sample in the high bit. The readers convert to this order and the writers convert from it.

DST is the lossless compression of SACD. The DSDIFF reader identifies DST and gives the DST frames. `dsp::DstDecoder` decodes them (see `docs/modules/dsp.md`). Dub copies DST frames as they are to DSDIFF, and decodes them for DSF and PCM.

Status: done in `dc_formats` (`deckcast/formats/dsd.hpp`).

## 3 DSD to PCM

`dc_dsp` converts DSD to float PCM at 44.1, 88.2, 176.4 or 352.8 kHz (or the matching 48 kHz rates). The filter follows the SACD study:

1. Stage 1: low-pass at 100 kHz and decimation to 352.8 kHz. A table of 256 values for each group of 8 taps gives the sum of 8 taps from one DSD byte.
2. Stage 2: a low-pass for the output rate (1023 taps at 21 kHz for 44.1 kHz) and decimation.
3. Gain: +6 dB, so that SACD 0 dB (50 % modulation) is PCM full scale.

The converter makes an output sample only where the centre of the two filters falls on an output instant. Thus output sample n is at input time n: there is no delay, and track cuts are exact to the sample. At the end, DSD silence (`0x69`) pushes out the last samples.

Tests measure the level and the delay at 1 kHz, the level at 20 kHz and the alias at 24 kHz. A benchmark measures the speed for DSD64 and DSD256.

Status: done in `dc_dsp` (`deckcast/dsp/dsd.hpp`).

## 4 DoP

DoP (DSD over PCM, version 1.1) puts 16 DSD bits and a marker byte (`0x05` and `0xFA` in turns) in each 24-bit PCM sample, at 1/16 of the DSD rate. A DAC that knows DoP plays the DSD bit-exact. `dc_dsp` packs DoP and unpacks it (done). `dc_audio` sends it to the output at 176.4 kHz (DSD64) or 352.8 kHz (DSD128) without gain, dither or resampling.

## 5 PCM to DSD

Status: done (`PcmToDsd` in `dc_dsp`, see `docs/modules/dsp.md`).

A sigma-delta modulator (order 5 or 7, with stable limits) converts float PCM to DSD64 or DSD128, after resampling to an integer factor. It is for masters that are only in PCM. The converter takes PCM at 1, 2, 4 or 8 times the base rate, and gives DSD64 to DSD512.

## 6 SACD images

An SACD ISO is an image of the DSD layer of an SACD (Scarlet Book). A computer drive cannot read the DSD layer of a pressed SACD, so Dub reads images only.

- The master TOC (sector 510, with copies at 511 and 512) gives the album and the disc text and the places of the two area TOCs.
- Each area TOC (2-channel and multi-channel) gives the tracks, their start and length in frames (75 frames each second), the text and the ISRCs, and whether the area is plain DSD or DST.
- The audio sectors hold frames of 1/75 second. A plain DSD64 stereo frame is 9408 bytes (4704 for each channel).

The reader gives each track as a `DsdAudio` stream (plain DSD) or as DST frames. Dub writes the tracks as DSF (plain DSD) or DSDIFF (DST, without a change), or as PCM through section 3.

A burned disc is not an SACD: SACD-only players play pressed discs only. Dub can burn DSD files to a DVD (an "SA-CD audio DVD" of DSF files) for players that play DSD files.

## 7 Order of work

1. DSF and DSDIFF read and write, DSD to PCM, DoP pack and unpack, with tests and benchmarks.
2. The SACD image reader.
3. DoP output in `dc_audio`.
4. PCM to DSD.
5. A DST decoder. Status: done (`dsp::DstDecoder`).

The mastering steps (DSDIFF Edited Master, DSD editing, DST encoder, SACD image writer) are in `docs/specs/hi-res-mastering.md`.
