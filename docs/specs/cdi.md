# CD-i authoring

This document is a plan. It gives the parts of core that DeckCast Dub needs to make CD-i titles (milestone 9 of the Dub roadmap). The format facts are in the clean-room description `dub/clean-room/cdi-format.md` in the project files, written from the public CD-i specification (Green Book) and checked against a real 1995 CD-i disc image. Use that description as the specification. Do not copy code from other CD-i programs.

## 1 Parts

| Part | Library | State |
| --- | --- | --- |
| Mode 2 sectors (Form 1 and Form 2), EDC and ECC | `dc_fs`, `deckcast/fs/cdi.hpp` | Done |
| Reader: disc label, path table, folders, files and real-time sectors | `dc_fs` | Done |
| Builder: one CD-i track as a BIN file, with real-time files | `dc_fs` | Done |
| ADPCM audio: levels A, B and C, mono and stereo, encode and decode | `dc_formats`, `deckcast/formats/cdi_audio.hpp` | Done |
| Images: DYUV, CLUT4, CLUT7, CLUT8, RL3, RL7 and RGB555, encode and decode; colour tables (median cut) | `dc_formats`, `deckcast/formats/cdi_image.hpp` | Done |
| Real-time record planner: interleave audio, video and data at the disc rate, and report a record that needs more than the disc gives | `dc_fs`, `deckcast/fs/cdi_plan.hpp` | Done |
| OS-9 program and data modules: header, parity and CRC | `dc_formats`, `deckcast/formats/os9_module.hpp` | Done |
| Player engine for the disc: an original OS-9/68000 program | separate build with a 68000 toolchain | To do |

## 2 Rules

- All functions are for worker threads. Do not use them on the audio thread.
- Each encoder has a decoder, and each pair has a round-trip test and a benchmark.
- The encoders follow the limits of the description: DYUV codes must not overflow the 0 to 255 range in the decoder; ADPCM must not clip in the decoder; each RL7 and RL3 line ends with a zero-length run.
