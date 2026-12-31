# dc_analog

`dc_analog` is layer 3 of core. It opens the files that ld-decode, vhs-decode and cvbs-decode make from a LaserDisc or a video tape. It shows the frames in colour, reads the codes of the disc, decodes the digital track of a LaserDisc, and writes video files, sound files and disc images. It uses `dc_base`, `dc_fs`, `dc_db`, `dc_formats` and `dc_media`, so it needs `DC_WITH_FFMPEG=ON`.

It does not decode the raw capture of the radio signal (`.lds`, `.ldf` or the raw files of a tape). A set must exist before this library can open it.

The clean-room description is `dub/clean-room/analog-captures-format.md` in the project files. It comes from the published standards, the public descriptions of the file formats and tests with real captures. ld-decode, vhs-decode and decode-orc have the GPL-3.0 licence. Do not copy or port their code into core, because core also has a commercial licence.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/analog/capture.hpp` | `open_capture`, `is_capture_file`, `Capture`, `CaptureInfo`, `CaptureFiles`, `CompositeFrame`, `VideoSystem` and `SystemTraits` |
| `deckcast/analog/disc_codes.hpp` | `DiscCodes`, `decode_disc_codes` and `read_biphase_code` |
| `deckcast/analog/colour.hpp` | `ColourDecoder`, `ColourOptions`, `ColourReport` and `to_rgba` |
| `deckcast/analog/efm.hpp` | `DigitalDecoder`, `DigitalSection`, `EfmFramer`, `CircDecoder`, `EfmStatistics`, `decode_position` and `decode_toc_entry` |
| `deckcast/analog/sound.hpp` | `SoundSource`, `open_analogue_sound`, `open_digital_sound`, `examine_digital_track` and `DigitalTrackReader` |
| `deckcast/analog/export.hpp` | `VideoExport`, `SoundExport`, `DigitalImageExport` and `FrameRange` |

These classes allocate memory and do file I/O. Do not use them on the audio thread. One thread at a time can use a `Capture`.

## File sets

`open_capture()` takes any video or metadata file of a set and finds the other files by their names.

| Kind | Video | Metadata | Sound | Digital track |
| --- | --- | --- | --- | --- |
| TBC | `.tbc`, and `_chroma.tbc` for a tape | `.tbc.db` (SQLite) or `.tbc.json` | `.pcm` | `.efm` |
| CVBS | `.cvbs`, or `.cvbsy` with `.cvbsc` | `.meta`, `.dropouts.meta` | `_audio_0.wav` to `_audio_7.wav` | `.efm` with `.efm.meta` |

`FieldCapture` holds the code that both kinds share. `TbcCapture` and `CvbsCapture` give only the places and the levels of their files. Both give a `CompositeFrame`, so the other parts of the library do not depend on the kind.

- The `.tbc.db` file is opened read-only. The library reads a `.tbc.json` file as a stream and does not keep the text, because the file of a full disc can have more than 1 GB.
- In a `CompositeFrame`, line *n* of the first field is row 2*n*, and line *n* of the second field is row 2*n* + 1. This is correct for 525 and for 625 lines.
- Black is 0 and white is 1.
- A field without a partner is not shown. A video file that ends early gives fewer frames.

## Colour

`ColourDecoder` measures the colour burst of each line. Thus it does not use the phase in the metadata, which can be wrong after a jump of the player.

1. It multiplies the signal by the reference of the line and filters it. The results are U and V.
2. For composite video, an adaptive comb filter compares the row with the rows above and below: one line away for NTSC, and two lines away for PAL and PAL-M. Where the rows do not agree, the filter uses only the row.
3. It puts U and V back on the subcarrier and subtracts them from the signal. The result is the luma.
4. It corrects the colour strength with the level of the burst, and fills the dropouts.

The output is `media::VideoPicture`: 4:2:2 with 10 bits, 480 rows for 525 lines and 576 rows for 625 lines.

Limits:

- SECAM and MESECAM pictures are grey.
- The comb filter uses one field. It has no 3D comb filter, which compares frames.

A frame without a steady burst is grey. `ColourReport` gives the level and the steadiness of the burst.

## Digital track

The digital track of a LaserDisc is the same as the track of a CD. The `.efm` file has the lengths between the edges of the signal. `DigitalDecoder` finds the frames, changes the 14-bit patterns to bytes, corrects the errors (CIRC) and gives sections of 2352 bytes with their sub-channels.

- The error correction delays the data by 111 frames (15 ms). A LaserDisc must have its digital sound earlier by this time. Some discs do not. The library does the same as a player: it does not move the sound. The NTSC disc of our tests has a digital sound that is 15 ms later than its analogue sound.
- A LaserDisc with NTSC uses ADR 4 for the position in the Q sub-channel. A CD uses ADR 1. The decoder accepts both.
- Sound errors that the correction cannot repair are smoothed in `open_digital_sound()`. A disc image keeps the bytes and counts the damaged sectors.

`examine_digital_track()` tells if the track has sound or data. LaserActive games and LV-ROM discs have data.

## Exports

Each export is a `dc::Job`, so it can report its progress and stop. The files appear only when the job is complete.

| Job | Output |
| --- | --- |
| `VideoExport` | FFV1 in `.mkv` (lossless) or ProRes 422 HQ in `.mov`, interlaced, with each sound as a track |
| `SoundExport` | One sound in a format of `media::Encoder`, for example WAV or FLAC |
| `DigitalImageExport` | A BIN file with raw sectors and a CUE sheet |

`SoundSource` keeps the length of the sound equal to the length of the video. When the difference is more than 10 ms, it adds silence or removes samples.

`DigitalImageExport` puts each sector at the place that its disc time gives. For a data track it uses the time in the header of the sector, because the time in the Q sub-channel can be some sectors away. A sector that the capture does not have gets zeros, and the report counts it. An image of a part of a disc starts at the first sector that the capture has.

## Benchmarks

`dc_analog_bench` on 4 processor cores, Release build:

| Benchmark | Work | Time |
| --- | --- | --- |
| `BM_ReadFrame` | One frame of NTSC, PAL | 0.35 ms, 0.60 ms |
| `BM_DecodeColour` | One composite frame of NTSC, PAL | 4.9 ms, 7.6 ms |
| `BM_DecodeColour` | One tape frame of NTSC, PAL | 2.1 ms, 3.2 ms |
| `BM_ToRgba` | One PAL picture | 1.5 ms |
| `BM_DecodeDigitalTrack` | 40 sections (0.53 s) | 2.4 ms |

The colour decoder uses one thread for each frame, and `VideoExport` decodes some frames at the same time. The comb filter is the hotspot.

## Tests

The tests make their own sets with `tests/analog_test_util.hpp`: colour bars, the metadata and a digital track with the full CIRC encoder. The encoder does not share code with the decoder.
