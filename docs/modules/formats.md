# dc_formats

`dc_formats` is layer 2 of core. It reads and writes the file formats that core handles without FFmpeg: uncompressed audio files, DSD audio files, CUE sheets and playlists. It uses only `dc_base`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/formats/pcm.hpp` | `PcmAudio`, `SampleFormat` and the integer and float sample conversions |
| `deckcast/formats/wav.hpp` | Read and write RIFF WAVE files |
| `deckcast/formats/aiff.hpp` | Read and write AIFF and AIFF-C files |
| `deckcast/formats/dsd.hpp` | Read and write DSD audio in DSF and DSDIFF files, and get DST frames |
| `deckcast/formats/cue.hpp` | Read and write CUE sheets |
| `deckcast/formats/m3u.hpp` | Read and write M3U and M3U8 playlists |
| `deckcast/formats/cdi_audio.hpp` | CD-i ADPCM audio: `CdiAudioFormat`, `cdi_audio_format`, `CdiAdpcmEncoder` and `CdiAdpcmDecoder` |
| `deckcast/formats/os9_module.hpp` | OS-9/68000 memory modules for CD-i programs: `make_os9_program`, `make_os9_data_module`, `read_os9_module`, `os9_seal_module`, `os9_crc` and `os9_header_parity` |
| `deckcast/formats/cdi_image.hpp` | CD-i image codings: `encode_dyuv`, `decode_dyuv`, `make_palette`, `map_to_palette`, `encode_clut`, `decode_clut` (CLUT4, CLUT7, CLUT8, RL3, RL7), `encode_rgb555` and `decode_rgb555` |

Each format has two levels of function:

- `decode_*`, `encode_*`, `parse_*` and `format_*` operate on data in memory. Use them for tests and for data that is not in a file.
- `read_*` and `write_*` operate on files. A write goes to a temporary file first and then replaces the target, so a failure does not leave a part-written file.

All functions return `dc::Result`. Bad data gives `ErrorCode::parse`. A valid file that core cannot read gives `ErrorCode::unsupported`. These functions are not for the audio thread, because they allocate and do file I/O.

## Uncompressed audio

`PcmAudio` holds interleaved `float` samples. `source_format` records the sample format of the file.

Integer samples convert to float with a full scale of 2^(bits-1). Thus the most negative integer gives exactly -1.0. The conversion back rounds and clamps. Integer values of 8, 16 and 24 bits come back unchanged after a conversion to float and back. 32-bit integer samples keep 24 bits of precision.

### WAV

| Direction | Formats |
| --- | --- |
| Read | PCM 8, 16, 24 and 32 bits; IEEE float 32 and 64 bits; `WAVE_FORMAT_EXTENSIBLE` with a PCM or float sub-format |
| Write | `uint8`, `int16`, `int24`, `int32` and `float32` |

The writer uses `WAVE_FORMAT_EXTENSIBLE` when the file has more than 2 channels or more than 16 bits, as Microsoft recommends. It sets the standard speaker positions for 1 to 8 channels.

The reader accepts a data size of 0 or 0xFFFFFFFF, which streaming writers use. Then it reads the bytes that are in the file. It does not read RF64 or BW64 (files over 4 GiB). These give `ErrorCode::unsupported`.

### AIFF

| Direction | Formats |
| --- | --- |
| Read | AIFF with 1 to 32 bits; AIFF-C with `NONE`, `twos`, `sowt`, `fl32` and `fl64` |
| Write | `int8`, `int16`, `int24` and `int32` as AIFF; `float32` as AIFF-C `fl32` |

The sample rate in AIFF is an 80-bit extended value. `extended_to_double` and `double_to_extended` convert it.

## DSD audio

`DsdAudio` holds 1-bit DSD audio: one byte vector for each channel, with the first sample in bit 7 of each byte. `samples` is the number of 1-bit samples in each channel. Silence is the byte `0x69` (`kDsdSilence`).

| Format | Read | Write |
| --- | --- | --- |
| DSF | 1 to 6 channels, all DSD rates, either bit order. The reader ignores the ID3v2 tag | 1 to 6 channels, low bit first, blocks of 4096 bytes, no tag |
| DSDIFF | Plain DSD, 1 to 6 channels, with the channel IDs | Plain DSD, with the channel IDs of `DsdAudio` or the standard IDs |
| DSDIFF with DST | `probe_dsd` and `read_dst_frames` give the frames without a decode. `decode_dsdiff` gives `ErrorCode::unsupported` | No |
| DSDIFF Edited Master | `read_dsdiff_metadata` gives the markers (`MARK`), the title (`DITI`), the artist (`DIAR`), the edited master ID (`EMID`) and the start time (`ABSS`) | `encode_dsdiff` and `write_dsdiff` with a `DsdiffMetadata` |

The rates are DSD64 (2.8224 MHz) to DSD1024, and the 48 kHz family (3.072 MHz and its multiples). `probe_dsd` reads only the header, so it can identify a file from its first bytes. A marker position is in DSD samples. DSDIFF stores it as hours, minutes, seconds and samples, so a position is exact. Track markers for an SACD go on SACD frames: `sacd_frame_samples()` gives the samples in one frame (1/75 s). `docs/specs/dsd.md` gives the plan for DSD in core.

## CUE sheets

`parse_cue` reads a sheet into a `CueSheet`: disc fields, `REM` lines, and `FILE` blocks with their `TRACK` blocks. Times are in CD frames (75 frames each second). `parse_msf` and `format_msf` convert `mm:ss:ff` text.

- The parser accepts UTF-8 with or without a byte order mark, LF or CRLF line ends, and commands in upper or lower case.
- Unknown commands are ignored.
- A `TRACK` before a `FILE`, or an `INDEX` before a `TRACK`, gives `ErrorCode::parse` with the line number.
- Text in a legacy code page passes through as bytes. The caller converts it.

`format_cue` writes CRLF line ends, because most CD software expects them. A CUE sheet cannot escape a double quote, so a double quote in a value becomes a single quote.

## Playlists

`parse_m3u` reads plain M3U and extended M3U (`#EXTM3U` and `#EXTINF`). Each `PlaylistEntry` has a location, a duration and a title. The parser ignores other comment lines. It accepts `#EXTINF` attributes, for example `tvg-name="A, B"`.

`format_m3u8` writes UTF-8 with LF line ends. It writes durations as whole seconds, because most players expect this.

Locations are text. Use these helpers to convert between locations and files:

- `is_url` tells if a location is a URL.
- `resolve_location` gives the file for a location, relative to the playlist folder. It reads a backslash as a folder separator on all platforms, so playlists from Windows operate on Linux and macOS.
- `make_location` gives a relative location with forward slashes when the file is in the playlist folder or below it. Otherwise it gives the absolute path.

## Verification

The tests use files that were built byte by byte from the format specifications. During development, the readers were also compared with FFmpeg for each supported sample format. The results were identical. FFmpeg also read the files that the writers made.

## CD-i audio and images

These codings are for CD-i titles (Dub milestone 9). The format facts come from the clean-room description `dub/clean-room/cdi-format.md`. The disc structure is in `dc_fs` (`deckcast/fs/cdi.hpp`).

**ADPCM audio.** One audio sector holds a block of 2304 bytes: 18 sound groups of 128 bytes.

| Level | Rate | Bits | Samples of each channel in one sector (mono / stereo) | One sector in (mono / stereo) |
| --- | --- | --- | --- | --- |
| A | 37 800 Hz | 8 | 2016 / 1008 | 4 / 2 |
| B | 37 800 Hz | 4 | 4032 / 2016 | 8 / 4 |
| C | 18 900 Hz | 4 | 4032 / 2016 | 16 / 8 |

- `CdiAudioFormat::coding()` gives the coding byte of the sector subheader. `cdi_audio_format(byte)` reads it and refuses the reserved values, for example 0x7F of digital video sectors.
- `CdiAdpcmEncoder::encode` takes the samples of one sector (interleaved for stereo). For each sound unit of 28 samples it tries the 4 filters and every range, and keeps the pair with the smallest error after decoding. The encoder keeps the filter history from one sector to the next.
- `CdiAdpcmDecoder::decode` multiplies each code by 2 to the power (8 − range) for level A, or (12 − range) for levels B and C. It adds the filter prediction (gains in units of 1/64, rounded down) and limits the result to 16 bits. Its output is the same, sample for sample, as the reference script of the clean-room description.

**Images.**

- `encode_dyuv` converts RGB to studio-range Y, U and V. It filters U and V with (1, 2, 1) / 4 and takes one U and V sample for each pixel pair. Then it delta-codes each line with the 16-step quantiser. Each code that it selects keeps the decoded value in the range 0 to 255. The start values of each line are in `CdiDyuvImage::starts`, because the program loads them into the player and not from the pixel data.
- `decode_dyuv` interpolates U and V between pixel pairs and gives full-range RGB.
- `make_palette` makes a colour table with the median-cut method. `map_to_palette` gives the nearest colour of the table for each pixel.
- `encode_clut` and `decode_clut` support CLUT4 (two pixels in each byte), CLUT7, CLUT8, RL7 and RL3. A run-length line ends with a run of length 0. A run of length 1 is not permitted: a run longer than 255 is split so that no part has length 1. When the last two pixels (RL7) or pixel pairs (RL3) of a line are not equal, the encoder repeats the second-last one.
- `encode_rgb555` and `decode_rgb555` use the two image stores: the upper bytes, then the lower bytes. The 5-bit levels are studio range: 2 is black.

The benchmarks are `BM_CdiAdpcmEncode`, `BM_CdiAdpcmDecode`, `BM_CdiDyuvEncode`, `BM_CdiDyuvDecode` and `BM_CdiPaletteRl7`.

**OS-9 modules.** The disc label names the program that a CD-i player starts. That program is an OS-9/68000 program module (description section 15).

- `make_os9_program` puts a 0x48-byte program header, the machine code, an empty initialized-data block and an empty reference table, the name and the CRC field together. CD-RTOS reads both tables when it starts a program: with M$IData = 0 the program did not start in an emulator test with player firmware. The code must be position independent. `Os9ProgramSpec::entry` is the offset of the first instruction in the code.
- `make_os9_data_module` makes a data module, for example a scene table that the program links to by name.
- `os9_seal_module` writes the header parity (offset 0x2E) and the 24-bit CRC (the last 3 bytes, complemented). Call it after each change to a module.
- `read_os9_module` checks the sync bytes, the size, the parity and the CRC. A correct module gives the CRC accumulator value 0x800FE3.
- The benchmark is `BM_Os9Crc`.
