# dc_sacd

`dc_sacd` is layer 3 of core. It has the data of SACD mastering (Dub milestone 8, step 5): the project of an SACD album, its rules check, its project file and the render of the DSD of its areas. It uses `dc_base`, `dc_formats` (the DSF and DSDIFF files) and `dc_dsp` (PCM to DSD, the DST decoder and the DSD edits).

The data model and the rules come from the rules sheet of the `deckcast/dub-re-psa` reference design (MECHANICS.md). The plan is `docs/specs/hi-res-mastering.md`, section 3. Do not copy code from the reference repository.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/sacd/project.hpp` | `Project`, `Disc`, `DiscType`, `Area`, `AreaKind`, `Clip`, `Track`, `ChannelGroups`, `TextChannel`, `CharacterSet`, `TextItem`, `TextType`, `Texts`, `Genre`, `GenreTable`, `Date`, `new_project`, `add_clip`, `tracks_from_clips`, `area_length`, `clip_start`, `text_of`, `set_text`, `format_timecode` and `parse_timecode` |
| `deckcast/sacd/check.hpp` | `check_project`, `CheckOptions`, `AudioProbe`, `AudioProbeFn`, `Issue`, `Severity`, `has_errors`, `is_valid_isrc` and `encoded_size` |
| `deckcast/sacd/render.hpp` | `render_area`, `render_area_audio`, `RenderReport`, `read_clip`, `probe_audio`, `PcmBlock`, `PcmReadFn`, `ClipReadFn`, `DsdSinkFn` and `kFrameBytes` |
| `deckcast/sacd/project_file.hpp` | `project_to_json`, `project_from_json`, `write_project` and `read_project` (format `deckcast-sacd-project`, version 1) |

## Project

An album has up to 8 text channels and one or more discs. A disc has a stereo area, a multi-channel area (5 channels, or 6 channels with LFE), or both. Times are SACD frames: 75 frames in one second. The longest area is 255:59:74.

The audio of an area is a list of clips. Each clip is a part of a DSD file (DSF or DSDIFF) or a PCM file, with a gain and fades. The clips follow each other without a gap. The tracks and their index points are times in this audio, so a track can start in the middle of a clip. `add_clip` adds a track for each clip. `tracks_from_clips` makes the tracks again from the clips.

Text is UTF-8 in the project. Each text channel has a character set and a language. The image writer changes the text to the character set of its channel.

## Rules check

`check_project` uses the rules of the verifier of the reference design. The options select the disc and the groups of checks: general, times, text, files and the match of the two areas. The issues are errors (the disc cannot be made) or warnings.

| Group | Rules |
| --- | --- |
| General | The set size (1 to 65535) and the number of discs, the disc numbers, the catalog numbers (16 characters), the genres, the dates, at least one area on each disc, the disc image name (1 to 32 characters of 0-9, A-Z and _), the track offsets, 1 to 255 tracks in an area, and the channel groups of each track for its area kind |
| Times | Clips with a length and fades that fit, the area time (255:59:74), the track order, tracks of at least 1 s inside the audio, at most 254 index points in a track, index points in order inside their track, and the index points of an area (6652 less one for each 3 tracks with index points) |
| Text | At most 8 text channels, ISO 639 languages, at most 10 items in a channel of a track, items without text, characters outside the character set, text in a channel that the album does not have, channels without area or track text, the master text (1984 bytes in each channel), the area text (1840 bytes), the track text (30 sectors of 2048 bytes in each channel) and the ISRCs |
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

## Tests and benchmarks

The tests make projects with each problem and look for its issue, and write and read project files. The render tests cut DSF, DSDIFF and DST files and compare the bits, convert PCM and measure the level, measure the level of a gain and of fades, and check the errors. The benchmarks check a large project (two areas of 255 tracks with 20 index points each), write it to JSON and read it back, render two cuts of a DSF file, and convert 1 s of PCM.
