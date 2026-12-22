# dc_sacd

`dc_sacd` is layer 3 of core. It has the data of SACD mastering (Dub milestone 8, steps 5 and 6): the project of an SACD album, its rules check, its project file, the render of the DSD of its areas and the SACD image writer. It uses `dc_base`, `dc_formats` (the DSF and DSDIFF files), `dc_dsp` (PCM to DSD, the DST decoder and encoder, and the DSD edits) and `dc_fs` (the block sinks of the image writer).

The data model and the rules come from the rules sheet of the `deckcast/dub-re-psa` reference design (MECHANICS.md). The plan is `docs/specs/hi-res-mastering.md`, section 3. Do not copy code from the reference repository.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/sacd/project.hpp` | `Project`, `Disc`, `DiscType`, `Area`, `AreaKind`, `Clip`, `Track`, `ChannelGroups`, `TextChannel`, `CharacterSet`, `TextItem`, `TextType`, `Texts`, `Genre`, `GenreTable`, `Date`, `new_project`, `add_clip`, `tracks_from_clips`, `area_length`, `clip_start`, `text_of`, `set_text`, `format_timecode` and `parse_timecode` |
| `deckcast/sacd/check.hpp` | `check_project`, `CheckOptions`, `AudioProbe`, `AudioProbeFn`, `Issue`, `Severity`, `has_errors`, `is_valid_isrc` and `encoded_size` |
| `deckcast/sacd/render.hpp` | `render_area`, `render_area_audio`, `RenderReport`, `read_clip`, `probe_audio`, `PcmBlock`, `PcmReadFn`, `ClipReadFn`, `DsdSinkFn` and `kFrameBytes` |
| `deckcast/sacd/image.hpp` | `write_sacd_image`, `ImageOptions`, `FrameCoderFn`, `ImageReport`, `ImageAreaReport`, `encode_sacd_text`, `kImageSector`, `kMasterTocSector` and `kFirstAreaSector` |
| `deckcast/sacd/project_file.hpp` | `project_to_json`, `project_from_json`, `write_project` and `read_project` (format `deckcast-sacd-project`, version 1) |

## Project

An album has up to 8 text channels and one or more discs. A disc has a stereo area, a multi-channel area (5 channels, or 6 channels with LFE), or both. Times are SACD frames: 75 frames in one second. The longest area is 255:59:74.

The audio of an area is a list of clips. Each clip is a part of a DSD file (DSF or DSDIFF) or a PCM file, with a gain and fades. The clips follow each other without a gap. The tracks and their index points are times in this audio, so a track can start in the middle of a clip. `add_clip` adds a track for each clip. `tracks_from_clips` makes the tracks again from the clips.

Text is UTF-8 in the project. Each text channel has a character set and a language. The image writer changes the text to the character set of its channel.

## Rules check

`check_project` uses the rules of the verifier of the reference design. The options select the disc and the groups of checks: general, times, text, files and the match of the two areas. The issues are errors (the disc cannot be made) or warnings.

| Group | Rules |
| --- | --- |
| General | The set size (1 to 65535) and the number of discs, the disc numbers, the catalog numbers (16 characters), the genres, the dates, at least one area on each disc, the disc image name (1 to 32 characters of 0-9, A-Z and _), the track offsets, 1 to 255 tracks in an area, and the channel groups of each track for its area kind (LF and RF, at least 3 channels in a multi-channel area, and at least 4 with LFE) |
| Times | Clips with a length and fades that fit, the area time (255:59:74), the track order, tracks of at least 1 s inside the audio, at most 254 index points in a track, index points in order inside their track, and the index points of an area (6652 less one for each 3 tracks with index points) |
| Text | At most 8 text channels, ISO 639 languages, at most 10 items in a channel of a track, items without text, characters outside the character set, control characters, text in a channel that the album does not have, channels without area or track text, the master text (1984 bytes in each channel), the area text (1840 bytes), the track text (30 sectors of 2048 bytes for all channels of an area) and the ISRCs |
| Files | A clip for each area, files that open, the channel count of the area, DSD64 for DSD files, clips inside their files, and a warning for plain DSD in a multi-channel area |
| Match | The track count, and the length, title, ISRC and genre of each track, in the stereo and the multi-channel areas |

The file checks use `CheckOptions::probe`, which the program gives (Dub uses `dc_formats` and `dc_media`). Without a probe, the check only looks for the files.

Estimates (as in the reference design): the code list of the Japanese genre table is not known, so the check accepts the codes 110 to 990 in steps of 10. The Asian character sets count two bytes for each character that is not ASCII, and the check does not have their code tables. The sizes of text count a zero byte at the end of each item.

## Render

`render_area` makes the DSD64 of an area, one clip at a time, and gives each clip to a sink. Thus only one clip is in memory. `render_area_audio` collects all the clips in one `DsdAudio`.

| Source | What the render does |
| --- | --- |
| DSF or DSDIFF with plain DSD64 | Cuts the frames of the clip (4704 bytes of each channel in a frame). The DSD bits do not change |
| DSDIFF with DST | Decodes the frames of the clip with `dsp::DstDecoder` |
| Other files (PCM) | `PcmReadFn` of the program reads the clip at 1, 2, 4 or 8 times 44.1 kHz, and `dsp::PcmToDsd` makes DSD64 of the exact length |

Then the gain of the clip and its fades change only their frames, through DXD (`dsp::apply_dsd_gain` and `dsp::apply_dsd_fade`). The edits stay inside the clip. The cut from one clip to the next is on a frame edge, with no change of the bits. The report gives the clips that kept their bits, the edits, the modulator resets and the largest error of a join.

`read_clip` reads a DSD file whole into memory. `probe_audio` reads the header of a DSD file (the first 1 MiB) for the rules check, and gives other files to the probe of the program.

## Image

`write_sacd_image(project, disc, read, sink)` writes the high density layer of one disc as an image of 2048-byte sectors without encryption. It checks the disc first, renders each area with `render_area`, and writes the image through an `fs::BlockSink` (a file or memory). The image is for archives, for players of SACD image files and for the check of the reader of `dc_fs`. It is not a cutting master: a pressed SACD needs encryption and the disc mark, which only licensed tools make.

| Sectors | Content |
| --- | --- |
| 0 to 509 | Zero |
| 510 to 519 | The master TOC: `SACDMTOC` (version 1.20, the album set, the catalog numbers, the genres, the date, the hybrid flag, the text channels and the place of each area TOC), eight `SACDText` sectors (the album and disc text of each channel) and `SACD_Man` |
| 520 to 529 and 530 to 539 | Two copies of the master TOC |
| 540 to 543 | Zero |
| From 544 | For each area (stereo first): TOC-1, the audio sectors and TOC-2, which is a copy of TOC-1 |

An area TOC has these parts, in this order. The first sector has the pointers to the parts that are not always there.

| Part | Sectors | Content |
| --- | --- | --- |
| `TWOCHTOC` or `MULCHTOC` | 1 | The highest byte rate, the format, the channels, the mute flags of the area, the play time, the audio sectors, the text channels and the area text of each channel |
| `SACDTRL1` | 1 | The first sector and the number of sectors of each track |
| `SACDTRL2` | 1 | The start, the length and the flags of each track (index points and mute flags) |
| `SACD_IGL` | 2 | The ISRC and the genre of each track |
| `SACD_ACC` | 32 | DST areas only: the access list, with the start sector of each step of frames and the largest error of a linear estimate |
| `SACDTTxt` | 3 to 32 | The text of the tracks in all channels, if there is text |
| `SACD_Ind` | 1 to 10 | The times of index 2 and higher, if a track has index points |

Audio sectors:

- Plain DSD uses the frame format "3 in 14": each sector has 32 bytes of header, records and a supplementary data packet of zeros, then 2016 bytes of the stream of frames. A frame is byte-interleaved by channel, with the first sample in bit 7. The last sector ends with a dummy frame: a padding packet with the time FF FF FF.
- In a DST area, the frames follow each other. The first packet of a frame has a frame record with its sector count, and a frame can start in the last sector of the frame before it. Zero bytes fill the space that is left.

The format permits plain DSD in the stereo area only. The writer uses `dsp::DstEncoder` on all the processors for the multi-channel area, and for the stereo area with `ImageOptions::encode_stereo`. A program can give its own coder (`FrameCoderFn`) for each area.

`ImageAreaReport::max_byte_rate` is the highest average of 15 frames. The format allows 839,680 bytes each second in the stereo area and 1,873,920 in the multi-channel area. Audio that the encoder cannot make smaller, such as noise in 6 channels, can be above the limit. Then the writer still makes the image and sets `over_byte_rate`.

A track can have fewer channel groups than its area. The writer sets the mute flags of the track and puts DSD silence in the channels that the track does not have.

Text: `encode_sacd_text` changes UTF-8 to ASCII or ISO 8859-1. The format does not allow control characters, such as a new line. The Asian character sets take ASCII text only, because core has no code tables for them. The album and disc text items go into the master text: title, performer (artist), message (publisher) and extra message (copyright), each also as phonetic text. The area text gives the area description (title) and the area copyright (extra message) in each channel. The items of a track are in the order of their types.

Limits:

- ASCII text in an Asian character set has one byte for each character. The format has two bytes for each character in these sets.
- The web links and the detailed lists of the access list are optional, and the writer does not write them.
- The copy management bits stay zero, because they are part of the copy protection.
- The image has no areas of copy protection, so it is a version 1.20 image. A version 2.0 disc must have them.

The layout comes from the documents of the format. The writer does not copy text or code from the documents or from other programs. The tests compare the fields of the image with the documents, read each image back with `fs::read_sacd` and compare each byte of the audio.

Images from core before this layout had the first area at sector 540, a different order of the parts, one track text part for each channel and no index points. `fs::read_sacd` still reads them.

## Tests and benchmarks

The tests make projects with each problem and look for its issue, and write and read project files. The render tests cut DSF, DSDIFF and DST files and compare the bits, convert PCM and measure the level, measure the level of a gain and of fades, and check the errors. The image tests write a stereo image and an image with a plain stereo area and a DST 6-channel area, read the TOCs, the text and the audio back with `dc_fs`, and refuse bad projects. They also check the order of the parts of the area TOC, the packets of each plain DSD sector, the access list, the byte rate, the mute flags and the DST encoder. The benchmarks check a large project (two areas of 255 tracks with 20 index points each), write it to JSON and read it back, render two cuts of a DSF file, convert 1 s of PCM, and write an image of 10 s of stereo with plain DSD, with DST sectors and with the DST encoder (`BM_WriteSacdImage`).
