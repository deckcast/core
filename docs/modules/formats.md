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
| DSDIFF with DST | `probe_dsd` and `read_dst_frames` give the frames without a decode. `decode_dsdiff` gives `ErrorCode::unsupported` | `DsdFileWriter` with `DsdFileKind::dsdiff_dst` writes DST frames as they are given, with `FRTE` and one `DSTF` chunk for each frame |
| DSDIFF Edited Master | `read_dsdiff_metadata` gives the markers (`MARK`), the title (`DITI`), the artist (`DIAR`), the edited master ID (`EMID`) and the start time (`ABSS`) | `encode_dsdiff` and `write_dsdiff` with a `DsdiffMetadata` |

The rates are DSD64 (2.8224 MHz) to DSD1024, and the 48 kHz family (3.072 MHz and its multiples). `probe_dsd` reads only the header, so it can identify a file from its first bytes. A marker position is in DSD samples. DSDIFF stores it as hours, minutes, seconds and samples, so a position is exact. Track markers for an SACD go on SACD frames: `sacd_frame_samples()` gives the samples in one frame (1/75 s). `docs/specs/dsd.md` gives the plan for DSD in core.

### Streaming writer

`DsdFileWriter` writes a DSF or DSDIFF file part by part, so that a long track or a multi-channel area does not need to be in memory:

1. `DsdFileWriter::create(file, format)` checks the `DsdFileFormat` (kind, rate, channels, channel IDs and the DSDIFF start time), opens `<file>.part` and writes the header.
2. `write(channels)` adds plain DSD: the same number of bytes for each channel, with the first sample in bit 7. `write_dst_frame(frame)` adds one DST frame (1/75 s) to a `dsdiff_dst` file.
3. `finish(metadata)` writes the end, sets the sizes in the header, adds the `DIIN` chunk of the metadata to a DSDIFF file, and gives the file its name.

A writer that is destroyed before `finish()` removes the part file. For plain DSD, the file has the same bytes as `encode_dsf` and `encode_dsdiff` give for the same audio. The writer does not encode or decode DST.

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
