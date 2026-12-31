# dc_formats

`dc_formats` is layer 2 of core. It reads and writes the file formats that core handles without FFmpeg: uncompressed audio files, DSD audio files, CUE sheets and playlists. It uses only `dc_base`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/formats/pcm.hpp` | `PcmAudio`, `SampleFormat` and the integer and float sample conversions |
| `deckcast/formats/wav.hpp` | Read and write RIFF WAVE files |
| `deckcast/formats/aiff.hpp` | Read and write AIFF and AIFF-C files |
| `deckcast/formats/dsd.hpp` | Read and write DSD audio in DSF and DSDIFF files, and get DST frames |
| `deckcast/formats/mpeg_audio.hpp` | Read MPEG audio frame headers (MP1, MP2, MP3), and find a constant or a variable bit rate |
| `deckcast/formats/cue.hpp` | Read and write CUE sheets |
| `deckcast/formats/dpm.hpp` | `DpmData`, `write_dpm_file`, `read_dpm_file` and `dpm_file_for`: the angles of the sectors of a disc and the `.dpm` file next to an image. See [cd-dpm.md](cd-dpm.md#data) |
| `deckcast/formats/m3u.hpp` | Read and write M3U and M3U8 playlists |
| `deckcast/formats/cdg.hpp` | CD+G packs: `cdg_pack_bytes`, `cdg_command`, `is_cdg_pack`, `cdg_parity_ok` and `cdg_add_parity` |
| `deckcast/formats/cdi_image.hpp` | CD-i image codings: `encode_dyuv`, `decode_dyuv`, `make_palette`, `map_to_palette`, `encode_clut`, `decode_clut` (CLUT4, CLUT7, CLUT8, RL3, RL7), `encode_rgb555` and `decode_rgb555` |
| `deckcast/formats/emu_bank.hpp` | E-mu E4 banks and Emulator X banks and samples: `EmuItemKind`, `emu_item_kind`, `read_emu_bank`, `emu_sample_info`, `decode_emu_sample`, `EmuSampleBank` and `open_emu_sample_bank` |
| `deckcast/formats/sample_bank.hpp` | One interface for the sample banks of samplers: `SampleInfo`, `BankSample` and `SampleBank` |
| `deckcast/formats/sp12.hpp` | E-mu SP-12 sound disks (D64 images): `Sp12Sound`, `Sp12Disk`, `sp12_stream`, `open_sp12_disk` and `has_sp12_disk` |
| `deckcast/formats/akai_sample.hpp` | Akai sample files: `AkaiSampleFamily`, `AkaiSample`, `open_akai_sample` and `encode_akai_sample` |
| `deckcast/formats/akai_text.hpp` | The characters of Akai names: `akai_text`, `akai_code` and `akai_ascii_name` |
| `deckcast/formats/ensoniq_instrument.hpp` | Ensoniq EPS, EPS-16 Plus and ASR instruments: `EnsoniqInstrument`, `open_ensoniq_instrument`, `open_efe_instrument`, `EnsoniqSound` and `encode_ensoniq_instrument` |
| `deckcast/formats/cmi_voice.hpp` | Fairlight CMI voices: `CmiVoice`, `is_cmi_voice`, `open_cmi_voice` and `encode_cmi_voice` |
| `deckcast/formats/sysex.hpp` | MIDI System Exclusive files and E-mu preset dumps: `split_sysex`, `read_emu_presets`, `write_emu_preset` and `emu_product_name` |
| `deckcast/formats/synth_sysex.hpp` | SysEx dumps of Yamaha, Roland, Korg and other makers, and the MIDI Sample Dump Standard: `SysexItem`, `read_sysex_items`, `sysex_maker_name`, `SdsSample`, `read_sds_samples` and `write_sds_sample` |
| `deckcast/formats/os9_module.hpp` | OS-9/68000 memory modules for CD-i programs: `make_os9_program`, `make_os9_data_module`, `read_os9_module`, `os9_seal_module`, `os9_crc` and `os9_header_parity` |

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
| DSF | 1 to 6 channels, all DSD rates, either bit order. The reader ignores the ID3v2 tag | 1 to 6 channels, low bit first, blocks of 4096 bytes. `encode_dsf` writes no tag. `DsdFileWriter` writes the ID3v2.3 tag of `DsdFileFormat::tag` |
| DSDIFF | Plain DSD, 1 to 6 channels, with the channel IDs | Plain DSD, with the channel IDs of `DsdAudio` or the standard IDs |
| DSDIFF with DST | `probe_dsd` and `read_dst_frames` give the frames without a decode. `decode_dsdiff` gives `ErrorCode::unsupported` | `DsdFileWriter` with `DsdFileKind::dsdiff_dst` writes DST frames as they are given, with `FRTE` and one `DSTF` chunk for each frame |
| DSDIFF Edited Master | `read_dsdiff_metadata` gives the markers (`MARK`), the title (`DITI`), the artist (`DIAR`), the edited master ID (`EMID`) and the start time (`ABSS`) | `encode_dsdiff` and `write_dsdiff` with a `DsdiffMetadata` |

The rates are DSD64 (2.8224 MHz) to DSD1024, and the 48 kHz family (3.072 MHz and its multiples). `probe_dsd` reads only the header, so it can identify a file from its first bytes. In a DSDIFF file, the audio chunk (`DSD `, `DST ` or `DSTF`) can go past the bytes that it gets; other chunks must be whole. A marker position is in DSD samples. DSDIFF stores it as hours, minutes, seconds and samples, so a position is exact. Track markers for an SACD go on SACD frames: `sacd_frame_samples()` gives the samples in one frame (1/75 s). `docs/specs/dsd.md` gives the plan for DSD in core.

### Streaming writer

`DsdFileWriter` writes a DSF or DSDIFF file part by part, so that a long track or a multi-channel area does not need to be in memory:

1. `DsdFileWriter::create(file, format)` checks the `DsdFileFormat` (kind, rate, channels, channel IDs and the DSDIFF start time), opens `<file>.part` and writes the header.
2. `write(channels)` adds plain DSD: the same number of bytes for each channel, with the first sample in bit 7. `write_dst_frame(frame)` adds one DST frame (1/75 s) to a `dsdiff_dst` file.
3. `finish(metadata)` writes the end, sets the sizes in the header, adds the `DIIN` chunk of the metadata to a DSDIFF file, and gives the file its name.

A DSF file gets the channel type of `dsf_channel_type()`: 5 channels are type 6 (front left, front right, centre, left surround, right surround) and 6 channels are type 7 (5.1), as the channels of SACD multi-channel areas. When `DsdFileFormat::tag` is not empty, `finish()` writes an ID3v2.3 tag after the audio and puts its offset in the DSF header. `encode_id3v23()` makes the tag: text frames for the title (`TIT2`), artist (`TPE1`), album (`TALB`), album artist (`TPE2`), composer (`TCOM`), ISRC (`TSRC`), year (`TYER`), track (`TRCK`) and disc (`TPOS`). Text with only code points below U+0100 is ISO-8859-1, and other text is UTF-16 with a byte order mark. DSD players read version 2.3 better than version 2.4.

A writer that is destroyed before `finish()` removes the part file. For plain DSD without a tag, the file has the same bytes as `encode_dsf` and `encode_dsdiff` give for the same audio. The writer does not encode or decode DST.

## MPEG audio frame headers

`mpeg_audio.hpp` reads the frame headers of MPEG-1, MPEG-2 and MPEG 2.5 audio, Layers I, II and III. It does not decode audio. Use it to find the bit rate mode of a file, for example before a data disc for MP3 players.

- `parse_mpeg_frame_header(word)` reads one 32-bit header. A reserved field, the free bit rate or a bad bit rate gives no value.
- `id3v2_size(bytes)` gives the size of the ID3v2 tags at the start of a file, with their footers.
- `scan_mpeg_audio(bytes)` skips the ID3v2 tags and finds the first frame whose next frame has the same version, layer and sample rate. Junk and false syncs before the audio are skipped.
- `read_mpeg_audio_info(file)` reads the tag headers from the file, then scans `kMpegScanBytes` (64 KiB) after them. A large cover image in the tag does not hide the audio.

The bit rate mode comes from the first frame:

| Tag in the first frame | Mode |
| --- | --- |
| `Xing` (LAME VBR and ABR) | variable |
| `VBRI` (Fraunhofer) | variable |
| `Info` (LAME CBR) | constant |
| No tag | variable when two frame headers in the scan have different bit rates, else constant |

The frame of a tag has no audio, so `frames`, `min_kbps` and `max_kbps` do not include it. The benchmark `BM_ScanMpegAudio` measures the worst case: 64 KiB of CBR frames without a tag.

## CUE sheets

`parse_cue` reads a sheet into a `CueSheet`: disc fields, `REM` lines, and `FILE` blocks with their `TRACK` blocks. Times are in CD frames (75 frames each second). `parse_msf` and `format_msf` convert `mm:ss:ff` text.

- The parser accepts UTF-8 with or without a byte order mark, LF or CRLF line ends, and commands in upper or lower case.
- Unknown commands are ignored.
- A `TRACK` before a `FILE`, or an `INDEX` before a `TRACK`, gives `ErrorCode::parse` with the line number.
- Text in a legacy code page passes through as bytes. The caller converts it.
- A `FILE` line in a track does not end the track. The next `INDEX` lines of the track are positions in the new file, and `CueIndex::file` gives that file. EAC writes such sheets when it puts the pregap of a track at the end of the file before it. `format_cue` writes the `FILE` line again before such an index.

`format_cue` writes CRLF line ends, because most CD software expects them. A CUE sheet cannot escape a double quote, so a double quote in a value becomes a single quote.

## Playlists

`parse_m3u` reads plain M3U and extended M3U (`#EXTM3U` and `#EXTINF`). Each `PlaylistEntry` has a location, a duration and a title. The parser ignores other comment lines. It accepts `#EXTINF` attributes, for example `tvg-name="A, B"`.

`format_m3u8` writes UTF-8 with LF line ends. It writes durations as whole seconds, because most players expect this.

Locations are text. Use these helpers to convert between locations and files:

- `is_url` tells if a location is a URL.
- `resolve_location` gives the file for a location, relative to the playlist folder. It reads a backslash as a folder separator on all platforms, so playlists from Windows operate on Linux and macOS.
- `make_location` gives a relative location with forward slashes when the file is in the playlist folder or below it. Otherwise it gives the absolute path.

## CD+G packs

A `.cdg` file has packs of 24 bytes (`cdg_pack_bytes`), with one 6-bit symbol in bits 5 to 0 of each byte. These functions operate on one pack:

- `is_cdg_pack()` tells if symbol 0 is `cdg_command` (9), the command of a graphics pack.
- `cdg_parity_ok()` checks the Q parity (symbols 2 and 3) and the P parity (symbols 20 to 23).
- `cdg_add_parity()` sets the two parities.

`dc_cd` gets the packs from the data of a drive. See [cd.md](cd.md#cdg). `BM_CdgParityMinute` checks the packs of one minute.

## CD-i images and OS-9 modules

Dub uses these parts to put a CD-i picture viewer on new Photo CDs. The format facts come from the clean-room description `dub/clean-room/cdi-format.md`. Do not copy code from other CD-i programs.

**Images.**

- `encode_dyuv` converts RGB to studio-range Y, U and V. It filters U and V with (1, 2, 1) / 4 and takes one U and V sample for each pixel pair. Then it delta-codes each line with the 16-step quantiser. Each code that it selects keeps the decoded value in the range 0 to 255. The start values of each line are in `CdiDyuvImage::starts`, because the program loads them into the player and not from the pixel data.
- `decode_dyuv` interpolates U and V between pixel pairs and gives full-range RGB.
- `make_palette` makes a colour table with the median-cut method. `map_to_palette` gives the nearest colour of the table for each pixel.
- `encode_clut` and `decode_clut` support CLUT4 (two pixels in each byte), CLUT7, CLUT8, RL7 and RL3. A run-length line ends with a run of length 0. A run of length 1 is not permitted: a run longer than 255 is split so that no part has length 1.
- `encode_rgb555` and `decode_rgb555` use the two image stores: the upper bytes, then the lower bytes. The 5-bit levels are studio range: 2 is black.

**OS-9 modules.** The disc label names the program that a CD-i player starts. That program is an OS-9/68000 program module.

- `make_os9_program` puts a 0x48-byte program header, the machine code, an empty initialized-data block, an empty reference table, the name and the CRC field together. CD-RTOS reads both tables when it starts a program, so the tables must be there. The code must be position independent. `Os9ProgramSpec::entry` is the offset of the first instruction in the code.
- `make_os9_data_module` makes a data module, for example a table that the program links to by name.
- `os9_seal_module` writes the header parity (offset 0x2E) and the 24-bit CRC (the last 3 bytes, complemented). Call it after each change to a module.
- `read_os9_module` checks the sync bytes, the size, the parity and the CRC. A correct module gives the CRC accumulator value 0x800FE3.

The benchmarks are `BM_CdiDyuvEncode`, `BM_CdiDyuvDecode`, `BM_CdiPaletteRl7` and `BM_Os9Crc`.

## E-mu E4 and Emulator X banks

An E-mu E4 sampler keeps its presets and samples in banks (type "E4B0" on an E4 volume, see `fs::EmuE4Volume`). No public description of this format exists. The layout comes from a black-box study of library banks that the requester owns. No program source was read.

- A bank is an IFF file: "FORM", the size (32-bit big-endian), "E4B0", then a "TOC1" chunk and the item chunks. The TOC has an entry of 32 bytes for each item: the chunk type, the chunk size, the offset of the chunk in the file (32-bit big-endian), the item number (16-bit big-endian) and the name (16 bytes). The chunk types are "E4P1" (a preset), "E3S1" (a sample) and "E4Ma" (the multimap).
- `read_emu_bank` reads the TOC. The bytes can be only the start of the file, so that a preview can list the items without reading the samples.
- An "E3S1" chunk has the item number and the name, then 32-bit little-endian fields: the byte offsets of the first and the last sample of the left and the right channel, of the loop start and of the loop end of each channel, the sample rate, and 16-bit flags (bit 0: the loop is on). The offsets count from the start of the chunk data. The samples are 16-bit little-endian: all of the left channel, then all of the right channel. A mono sample has no right channel.
- `emu_sample_info` gives the sample rate, the channels, the frames and the loop in frames. `decode_emu_sample` gives the samples as `PcmAudio`, which `write_wav` writes.

### Emulator X banks and samples

E-mu Emulator X keeps a bank in two parts: a bank file (.exb) with the presets, and one sample file (.ebl) for each sample in the "SamplePool" folder next to the bank. Both are IFF files of type "E5B0". No public description of this format exists. The layout comes from a black-box study of the Emulator X sample sets that the requester owns (AstroTones, PROcussion and Proteus 1: 3 banks and 412 sample files). No program source was read.

- The TOC chunk is "TOC2". Each entry has 78 bytes: the chunk type, the chunk size minus 2, the offset of the chunk (32-bit big-endian), the item number (16-bit big-endian) and a name of 32 UTF-16LE characters. The chunks have no pad byte.
- A bank has "E5P1" chunks (the presets), "E5SL" chunks (the sample links) and an "EMSl" chunk that the TOC does not list. A sample link has the number of a sample. The sample is the file "BANKSLnnn.ebl" in the "SamplePool" folder, where BANK is the name of the bank file and nnn is the number with 3 digits.
- A sample file has one "E5S1" chunk. The chunk data has the number, 4 bytes, the name, 4 bytes, and then the same eight offset fields and the rate as "E3S1" (at offset 74). Bit 16 of the next 32-bit field is the loop. The byte at offset 116 is 1 for a mono sample and 3 for a stereo sample. A mono sample has other values in its right channel fields, which are not used.
- `read_emu_bank` sets `EmuBank::emulator_x` for these files. `emu_item_kind` gives the kind of an item of both formats: preset, sample, sample link or other.

The tests write banks with `tests/emu_bank_writer.hpp`: presets, a stereo sample with a loop and a mono sample, and damaged banks, and Emulator X banks and sample files. The benchmarks are `BM_DecodeEmuSample` and `BM_DecodeEmulatorXSample` (a stereo sample of 10 seconds). `dc_disc_image e4-bank FILE [FOLDER]` lists the items of an E4 bank or an Emulator X file, and writes its samples as WAV files.

## Sample banks

`SampleBank` is one interface for the banks of samplers and drum machines. `samples()` gives each sample with its number, its name and its facts (`SampleInfo`: the rate, the channels, the frames, the loop and the root key). `decode(index)` gives the sample as `PcmAudio`, as it is stored: the reader does not add a fade or make another change. `format_name()` names the format. A program uses the same calls for each format, for example for a preview or a WAV export.

- `open_emu_sample_bank` gives an E4 bank or an Emulator X sample file as an `EmuSampleBank`. It lists the sample items ("E3S1" and "E5S1"). The presets and the sample links are not samples of the file, so it does not list them. `EmuSampleInfo` is the same type as `SampleInfo`.
- `open_sp12_disk` gives an E-mu SP-12 disk as an `Sp12Disk` (see the next section).
- `open_ensoniq_instrument` and `open_efe_instrument` give an Ensoniq EPS, EPS-16 Plus or ASR instrument as an `EnsoniqInstrument` (see "Ensoniq instruments").
- `open_akai_sample` gives an Akai S900, S1000 or S3000 sample file as an `AkaiSample`, a bank of one sample (see "Akai samples").
- `open_cmi_voice` gives a Fairlight CMI voice as a `CmiVoice`, a bank of one sample (see "Fairlight CMI voices").

The `encode_*` functions of the samplers make files from mono `PcmAudio`. Mix the channels and change the rate before the call. All of them keep the loop.

## E-mu SP-12 disks

The E-mu SP-12 drum machine writes its sample memory to a Commodore 1541 floppy, which is kept as a D64 image. No public description of this format exists. The layout comes from a black-box study of five SP-12 disk images that the requester supplied. The requester checked the decoded sounds by ear. No program source was read.

- The SP-12 does not use the 1541 file system. `sp12_stream` puts the sectors in the order of the SP-12: track 1 to track 35 without track 18; on each track, sector 0, then each 12th sector (tracks 1 to 17) or each 11th sector (track 19 and after), or the next free sector when that sector is already used.
- The first 1280 bytes of the stream are the RAM of the SP-12. At byte 161h there are 8 pairs of 16-bit little-endian values: the start and the length of each user sound, in samples. Bytes 189h and 18Bh give the end of the used memory of bank 0 and of bank 1. From byte 27Fh there is one record of 10 bytes for each sound: bit 0 of the second byte gives the bank, and the record ends in FDh FFh.
- In each bank the sounds follow each other. The memory after the last sound can hold an old sound, up to the end of the used memory.
- The sample data starts at stream byte 1280. Each 3 bytes hold 2 samples of 12 bits (offset binary, 800h is the centre). Bank 1 starts at sample 6 of the data. Bank 0 starts 6 samples after (end of bank 1 / 256 + 2) × 256.
- `Sp12Disk` gives each sound with samples as "Sound N", mono at 26040 Hz. `raw` gives the 12-bit values as they are stored. `sounds()` gives the bank, the start, the length and the place in the data of each sound.
- `open_sp12_disk` refuses an image that is too short, a record that does not end in FDh FFh, and a sound outside its bank or the disk. `has_sp12_disk` also asks for one sound or more.

Some sounds stop abruptly, because the next sound in the bank starts on the next sample. The reader gives them as they are stored.

The tests write SP-12 images with `tests/sp12_writer.hpp`: the sector order, sounds in both banks with exact 12-bit values, and damaged tables. The benchmark is `BM_Sp12OpenDecode` (one sound of 60000 samples).

## Ensoniq instruments

The instrument files of the Ensoniq EPS, EPS-16 Plus and ASR have no public description. The layout comes from a black-box study of public disk images on the Internet Archive (EPS and EPS-16 Plus disks, some also kept as separate EFE files to compare). No program source was read. `fs::EnsoniqVolume` gives the files of a disk.

- An EFE file (the Giebler file image of one Ensoniq file) has a header of 512 bytes: CR LF, "Eps File:", the name at byte 18, the byte 1Ah at byte 49, the file type at byte 50 and the size in blocks at bytes 52 and 53. `read_efe` gives the type, the name, the size and the bytes. `has_efe_header` checks the header.
- The instrument is a sequence of 16-bit words, most significant byte first. Most parameters use the high byte of a word. The file is a heap of objects. The size of an object is in its first two words: the high byte of word 0 is bits 0 to 7, and bits 4 to 15 of word 1 are bits 8 to 19, in units of 8 words. Words 5 to 16 hold the name of the object.
- The instrument object starts the file and has the size of the whole instrument. The first child object starts at word 328. A layer object has 112 words. A wavesample object has a header of 144 words. When it has sample data, the samples follow the header, one signed 16-bit value in each word (the EPS uses the high 13 bits). A wavesample of 144 words uses the samples of another wavesample, so the reader does not list it.
- Words 120, 124, 128 and 132 of a wavesample header hold the sample start, the sample end, the loop start and the loop end: signed 32-bit values, one byte in the high byte of each word. Each value / 512 is a sample index in the data of the object. The high byte of word 119 is the loop mode (0: no loop). The high byte of word 85 is the root key, and words 137 and 138 are the key range.
- Word 136 gives the sample rate: 625000 × 256 / word (1400h is 31250 Hz). The value 0100h is 44100 Hz and a smaller value is 48000 Hz. The study checked these rates with the pitch of about 60 tonal samples and their root keys.
- `EnsoniqInstrument` gives each wavesample with sample data, mono, from its sample start to its sample end, with its loop when the loop mode is not 0. `ensoniq_sample_rate` converts the rate word. `wavesamples()` gives the place of the data, the keys, the rate word and the loop mode.
- Some factory instruments give a sample end that is 1 sample past the data of the object. The reader then uses the last sample as the end.
- `open_ensoniq_instrument` refuses an instrument whose size is not inside the bytes, and an object that runs past the end of the instrument. `open_efe_instrument` also refuses an EFE file of another type.
- An instrument that is too large for one disk is in parts on more disks. Each part is a file with the same name and type, and byte 22 of the directory entry gives the part number (1, 2, ...). The parts joined in sequence give the instrument. With `EnsoniqParts::allow_first_part`, `open_ensoniq_instrument` also opens only the first part (or the first parts): it gives the wavesamples whose data is fully in the bytes, and `complete()` is false. A real disk set (an EPS-16 Plus piano on 2 disks) gives 13 of 16 wavesamples from part 1 and all 16 from the joined parts.

- The instrument object has a table with the place of each layer (from word 50) and of each wavesample (from word 68), in units of 8 words. A layer has the number of the wavesample for each key from 21 to 108, at words 24 to 111. The study checked these tables on 56 instruments.
- `encode_ensoniq_instrument` makes an instrument with one layer from up to 127 sounds. Each sound has a key range. The settings that the study does not explain (envelopes, filters, output) have the most common values of new samples ("UNNAMED WS") on the disks. Up to 262 samples of silence follow the last sound, because the file has whole blocks. The instruments were not tested on a sampler.

The tests write instruments and EFE files with `tests/ensoniq_instrument_writer.hpp`: looped and unlooped wavesamples, a wavesample without data, an end 1 sample past the data, the first part of a split instrument, the rate words, and damaged sizes. The benchmark is `BM_EnsoniqInstrumentOpenDecode` (one wavesample of 60000 samples) and `BM_EnsoniqInstrumentEncode` (8 sounds of 60000 samples).

## Akai samples

The sample files of the Akai S900, S950, S1000, S1100, S2000, S2800, S3000 and S3200 have no public description. The layout comes from a black-box study of the public Akai factory library disks on the Internet Archive. No program source was read. `fs::AkaiVolume` gives the files of a disk. All the values are least significant byte first.

- An S900 sample has a header of 60 bytes. Bytes 0 to 9 are the name in ASCII. Bytes 10h to 13h are the number of samples, bytes 14h and 15h the sample rate in Hz, and bytes 16h and 17h the pitch in 1/16 semitone (960 is C3). Byte 1Ah is the play mode: "O" one shot, "L" loop, "A" alternating loop. Bytes 1Ch to 1Fh are the end point and bytes 24h to 27h the loop length.
- The S900 data has 12-bit values in 3 bytes for each 2 samples. With n samples and h = n / 2, sample i (i < h) is byte 2i + 1 and the high 4 bits of byte 2i. Sample h + i is byte 2h + i and the low 4 bits of byte 2i. The study found this order from the smoothness of the decoded data.
- An S1000 sample has a header of 150 bytes, then signed 16-bit values. Byte 0 is 3. Byte 2 is the root key. Bytes 3 to 14 are the name in the Akai code. Byte 16 is the number of loops. Bytes 26 to 29 are the number of samples. The first loop has its end point at bytes 38 to 41 and its length at bytes 44 to 47. Bytes 138 and 139 are the sample rate.
- An S3000 sample (type F3h on an S3000 disk) has the same first 150 bytes, then 42 more header bytes. Its data starts at byte 192 (`AkaiSampleFamily::s3000`).
- The loop starts at the end point minus the length and stops 1 sample before the end point. The study checked that the samples at the two ends of the loops agree.
- `AkaiSample` gives the sample, mono, with all the stored samples, its rate and its loop. `root_key()` gives the root key. `open_akai_sample` refuses a file that is shorter than its header or its sample count, an S1000 file without the mark 3, and a rate of 0.
- `encode_akai_sample` makes a sample file. The other header bytes have the values that the factory samples share. When a loop of an S1000 or S3000 sample ends on the last sample, the first sample of the loop follows it, because the loop must end before the last sample. The files were not tested on a sampler.

The tests write S900, S1000 and S3000 samples with `tests/akai_sample_writer.hpp`: exact 12-bit and 16-bit values, loops, a one-shot sample and damaged files. The benchmarks are `BM_AkaiS900OpenDecode` and `BM_AkaiS1000OpenDecode` (60000 samples each), and `BM_AkaiSampleEncode` for each family.

## Fairlight CMI voices

A voice file (.VC) of the Fairlight CMI Series I, II and IIx has 21888 bytes. The layout comes from a study of 1683 different voices on public disk images, which were compared with public WAV files of the same voices, and from the public "CMI Operation Manual". No program source was read. `fs::QdosVolume` gives the files of a disk.

- Bytes 0 to 14FFh are the settings of the voice. Byte 83h is the mode. Mode 4 is a sampled or drawn voice of 128 segments. Mode 1 is a voice of 32 segments that the CMI makes from harmonics.
- Bytes A0h to A7h are the name of the control file (.CO) of the voice, or spaces.
- Byte 1332h is the first segment of the loop and byte 1333h the last one. Byte 133Bh is 1 when the loop is on.
- Bytes 1500h to 54FFh are the waveform: 128 segments of 128 samples. A sample is one unsigned byte, and 80h is the centre.
- The file has no sample rate. The manual says that a voice is in tune when one segment holds one cycle. The key A (110 Hz, MIDI key 45) then plays 14080 samples in a second. So the reader gives 14080 Hz and the root key 45.
- `encode_cmi_voice` makes a voice of mode 4 from audio at 14080 Hz, with at most 16384 samples (1.16 seconds). A loop moves to whole segments. The other settings have the most common values of the study. The voices were not tested on a CMI.

The tests check the waveform, the loops, the two modes, short audio and files that are not voices. The benchmarks are `BM_CmiVoiceOpenDecode` and `BM_CmiVoiceEncode`.

## MIDI SysEx files and E-mu presets

A SysEx file (.syx) holds MIDI System Exclusive messages one after the other. The preset library files of the E-mu sound modules (.EMU) are SysEx files too. The frame of a message comes from the MIDI 1.0 specification. The layout of an E-mu preset dump comes from a black-box study of the Proteus preset library files that the requester found (EMU_UTIL.DOC of these libraries says that the files are raw SysEx data). No program source was read.

- `split_sysex` finds the messages: F0h, the manufacturer ID (one byte, or 00h and two more bytes), data bytes below 80h, and F7h. A byte outside a message that is not F0h, a status byte in a message and a message with no F7h give `parse`.
- An E-mu preset dump is F0h 18h, the product ID (04h for Proteus), the device ID, 01h, the preset number (two 7-bit bytes, low byte first), the parameters, a checksum and F7h. Each parameter is a 14-bit value in two 7-bit bytes, low byte first. The checksum is the sum of the parameter bytes, modulo 128. The first 12 parameters are the characters of the preset name. A Proteus preset has 128 parameters, so its message has 265 bytes, and a bank of 64 presets has 16,960 bytes.
- `read_emu_presets` gives each preset dump with its number, name, parameters and a flag for a good checksum. Other messages are left out.
- `write_emu_preset` writes one preset dump again with a new preset number and device ID, for example to send one preset of a bank to another location.

The tests write banks of presets and read them back, with a bad checksum and other messages in the file. The benchmark is `BM_ReadEmuPresets` (1000 preset dumps).

## SysEx dumps of other makers and the Sample Dump Standard

`read_sysex_items` reads the patches and the messages of a SysEx file of any maker. The manufacturer IDs and the Sample Dump Standard come from the MIDI 1.0 specification; the Yamaha and Roland layouts come from the MIDI implementation charts in the owner's manuals. No program source was read.

- Yamaha bulk dumps (43h): F0h 43h 0nh, the format, the byte count (two 7-bit bytes, high byte first; the reader also accepts an 8-bit count such as 10h 00h for 4096 bytes, as the TX81Z manual shows it), the data, the checksum and F7h. The reader gives each voice with its name for format 00h (one DX7 voice, 155 bytes), 09h (32 DX7 voices, 4096 bytes), 03h (one voice of the DX21, DX27, DX100, TX81Z or DX11, 93 bytes) and 04h (32 of these voices, 4096 bytes). Another format gives one item, for example "format 7Eh". A checksum is good when the sum of the data and the checksum is a multiple of 128.
- Roland data set messages (41h, command 12h): the reader names the model (D-50, the MT-32 and LA synthesizers, GS, JV-1080 and JV-2080, else the model ID in hexadecimal), checks the checksum (the sum of the address, the data and the checksum is a multiple of 128) and gives the address. In the 4-byte address maps of the later instruments (for example the JV-1080, the JUNO-D and the MC-909, from their MIDI implementation documents), a data set at an address xx yy 00 00 whose first 12 data bytes are text gives a name: the name of a patch, a performance or a rhythm set. The D-50 and other 3-byte maps are not named yet.
- Korg messages (42h, 3nh): the reader gives the model ID and the function. The data is converted from groups of 8 MIDI bytes (the first byte of a group holds bit 7 of the other 7). For the TRITON family (TRITON, Studio, Rack and Le), the KARMA, the Trinity, the MS2000, the microKORG and the Z1, the reader takes the program and combination dumps (4Ch and 4Dh for the memory, 40h and 49h for the current program or combination) from the MIDI implementation document of each model (found in the Internet Archive): the bytes before the data, the size of one program or combination, and the name at its start. A bank dump gives one item for each program. For another model, when the data starts with 4 to 16 characters of text, the text is the name, to two spaces.
- E-mu preset dumps give their presets, as `read_emu_presets` does. A message of another maker gives one item with the name of the maker (from a table of the makers that sound files use most), or "Maker XXh".
- `read_sds_samples` decodes each Sample Dump Standard dump: the header (subID 01h: the sample number, the bits, the period in nanoseconds, the length and the loop) and the data packets after it (subID 02h: 120 bytes and a checksum, the XOR of the bytes from 7Eh to the end of the data). Each word takes (bits + 6) / 7 bytes, most significant bits first and left-justified; 0 is the lowest value. A packet with a bad checksum is counted and kept.
- `write_sds_sample` writes the first channel of audio as a dump of 8 to 28 bits, with no loop.

The tests write Yamaha banks and single voices with good and bad checksums, the GS reset message of Roland, a JUNO-D patch name, a JV-1080 user patch name, a TX81Z bank with an 8-bit byte count, a Korg program name, a TRITON bank and an MS2000 program, Korg and other messages, and Sample Dump Standard dumps of 8, 16 and 24 bits that they read back. The benchmark is `BM_SdsDecode` (one second of 16-bit audio). No dump from a real instrument was tested yet.

## Verification

The tests use files that were built byte by byte from the format specifications. During development, the readers were also compared with FFmpeg for each supported sample format. The results were identical. FFmpeg also read the files that the writers made. The MPEG audio scan was compared with files from the LAME encoder in FFmpeg: CBR with an Info tag, VBR with a Xing tag, VBR without a tag, and MP2. Each gave the correct mode.
