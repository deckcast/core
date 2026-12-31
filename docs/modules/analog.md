# dc_analog

`dc_analog` is layer 3 of core. It decodes the raw capture of a LaserDisc, and opens the files that ld-decode, vhs-decode and cvbs-decode make from a LaserDisc or a video tape. It shows the frames in colour, reads the codes of the disc, decodes the digital track of a LaserDisc, and writes video files, sound files and disc images. It uses `dc_base`, `dc_fs`, `dc_db`, `dc_dsp`, `dc_formats` and `dc_media`, so it needs `DC_WITH_FFMPEG=ON`.

It does not decode the raw capture of a tape. A set must exist before this library can open a tape.

The clean-room description is `dub/clean-room/analog-captures-format.md` in the project files. It comes from the published standards, the public descriptions of the file formats and tests with real captures. ld-decode, vhs-decode and decode-orc have the GPL-3.0 licence. Do not copy or port their code into core, because core also has a commercial licence.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/analog/capture.hpp` | `open_capture`, `is_capture_file`, `Capture`, `CaptureInfo`, `CaptureFiles`, `CompositeFrame`, `VideoSystem` and `SystemTraits` |
| `deckcast/analog/rf_source.hpp` | `RfSource`, `open_rf_source` and `is_rf_file`: the raw captures |
| `deckcast/analog/rf_decode.hpp` | `RfDecode`, `RfDecodeOptions`, `RfDecodeReport` and `examine_rf` |
| `deckcast/analog/disc_codes.hpp` | `DiscCodes`, `decode_disc_codes` and `read_biphase_code` |
| `deckcast/analog/colour.hpp` | `ColourDecoder`, `ColourOptions`, `ColourReport` and `to_rgba` |
| `deckcast/analog/efm.hpp` | `DigitalDecoder`, `DigitalSection`, `EfmFramer`, `CircDecoder`, `EfmStatistics`, `decode_position` and `decode_toc_entry` |
| `deckcast/analog/sound.hpp` | `SoundSource`, `open_analogue_sound`, `open_digital_sound`, `examine_digital_track` and `DigitalTrackReader` |
| `deckcast/analog/export.hpp` | `VideoExport`, `SoundExport`, `DigitalImageExport` and `FrameRange` |

These classes allocate memory and do file I/O. Do not use them on the audio thread. One thread at a time can use a `Capture`.

## Raw captures of a LaserDisc

`RfDecode` is a `dc::Job` that changes a raw capture to a TBC set. The other parts of the library then open this set, so they do not know where it comes from.

`open_rf_source()` reads these files:

| Extension | Samples |
| --- | --- |
| `.ldf`, `.flac` | FLAC with one channel. A rate of 40000 in the header means 40 MHz |
| `.lds` | 10 bits, 4 samples in 5 bytes, the highest bit first |
| `.s16`, `.raw`, `.u16`, `.r16` | 16 bits, low byte first |
| `.s8`, `.u8`, `.r8` | 8 bits |

### Stages

| Stage | Class | Threads |
| --- | --- | --- |
| Read the capture as chunks of 11 ms | `RfSource` | Many for FLAC |
| Change the carriers to signals: video, sync, two sounds and the digital track | `RfDemodulator` | One for each chunk |
| Find the pulses and the fields | `FieldFinder` | One, in order |
| Make the rows of a field at 4 times the subcarrier | `FieldRenderer` | One for each field |
| Make the analogue sound | `SoundRenderer` | One, in order |
| Find the bits of the digital track | `DigitalSlicer`, `BitDetector` | One, in order, at the same time as the others |
| Write the files | `TbcWriter` | One, in order |

The number of threads and the type of the processor do not change the files.

### Method

- **Filters.** One FFT of 8192 samples goes to all the signals. Each signal uses only its band, with a shorter inverse FFT. The filters have the inverse of the pre-emphasis and of the delay in the standard.
- **Frequency.** The frequency of a carrier is the angle between two complex samples. A polynomial gives the angle.
- **Fine detail.** The optics lose more detail near the centre of the disc. The decoder compares the colour burst with its correct level and corrects the filter, one time in 0.7 s.
- **Time base.** The sync pulses give the start of each line. The phase of the colour burst then corrects the start to a small part of a sample. A filter with 12 points makes the samples.
- **Speed of the disc.** A disc that is not exactly round changes the frequency of the sound carriers. The length of the lines gives this error, and `SoundRenderer` removes it.
- **Digital track.** The optics mix each bit with the bits around it. `BitDetector` is a Viterbi detector: it compares the signal with the 12 patterns of 5 bits that EFM permits, and follows slow changes. With a simple comparison, 2 of the 6 test discs had damaged sectors.
- **Dropouts.** A part is damaged when the carrier is weak or the level is not possible.

### Vector instructions

`src/rf/kernels.inl` has the inner loops. The build compiles this file for each x86-64 processor, for AVX2 and for AVX-512, and `dc::cpu_level()` selects a version. On Arm, the compiler uses NEON. No version joins a multiplication and an addition, so all versions give exactly the same numbers. The file must not use inline functions of other headers: read the comment at its start before you change it.

### Limits

- It decodes NTSC and PAL. It finds the system from the signal.
- It does not expand the CX noise reduction of the sound.
- It does not decode Dolby Digital (AC-3) on the right sound carrier. The capture keeps the signal.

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

| `BM_DemodulateDisc` | 11 ms of a capture, one thread | 3.5 ms |
| `BM_PhaseSteps` | 4096 angles with SSE2, AVX2, AVX-512 | 17 µs, 10 µs, 4.6 µs |
| `BM_DetectBits` | 100000 bits (23 ms) | 2.3 ms |

A real NTSC capture of 3.04 s in FLAC took 1.9 s on 4 cores. ld-decode with 4 threads took 20.5 s on the same computer. `examine_rf()` and the start of the decode take about 0.3 s of this time.

The work of all threads for a FLAC capture with a digital track (instructions, measured with Callgrind):

| Part | Share |
| --- | --- |
| FLAC decode in FFmpeg | 50 % |
| FFTs and filters of `RfDemodulator` | 25 % |
| Digital track | 10 % |
| Rows of the fields | 5 % |
| Copies, files and other work | 10 % |

The colour decoder uses one thread for each frame, and `VideoExport` decodes some frames at the same time. The comb filter is the hotspot.

## Tests

The tests make their own sets with `tests/analog_test_util.hpp`: colour bars, the metadata and a digital track with the full CIRC encoder. The encoder does not share code with the decoder. `tests/rf_test_util.hpp` makes the radio signal of a disc from the numbers in the standards: the picture, the codes, the sound and the digital track.
