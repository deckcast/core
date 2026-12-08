# dc_tags

`dc_tags` is layer 3 of core. It reads and writes the metadata tags of audio files. It uses `dc_base`. TagLib does the work. TagLib is a private dependency: the public header does not include TagLib headers.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/tags/tags.hpp` | `TrackTags`, `Picture`, `AudioProperties`, `FileTags`, `WriteOptions`, `read_tags`, `read_properties`, `read_file`, `write_tags` and `is_supported_extension` |

These functions are not for the audio thread, because they allocate and do file I/O. Use them on a loader thread or a scan thread.

## Formats

TagLib reads and writes MP3 (ID3v2, ID3v1 and APE), FLAC, Ogg Vorbis, Opus, Speex, M4A and ALAC (MP4 atoms), WAV and AIFF (ID3v2 chunk and RIFF INFO), WMA (ASF), APE, WavPack, Musepack, TrueAudio, DSF, DSDIFF and Matroska.

`is_supported_extension()` tells if TagLib knows the file extension. It does not open the file.

## One tag model

`TrackTags` holds the tags in one form for all formats. TagLib converts each field to the frame, comment or atom of the format.

| Field | TagLib property | ID3v2 frame |
| --- | --- | --- |
| `title`, `artist`, `album` | `TITLE`, `ARTIST`, `ALBUM` | `TIT2`, `TPE1`, `TALB` |
| `album_artist` | `ALBUMARTIST` | `TPE2` |
| `genre`, `composer`, `comment` | `GENRE`, `COMPOSER`, `COMMENT` | `TCON`, `TCOM`, `COMM` |
| `grouping` | `GROUPING` | `GRP1` |
| `work` | `WORK` | `TIT1` |
| `label` | `LABEL` | `TPUB` |
| `isrc` | `ISRC` | `TSRC` |
| `catalog_number`, `barcode` | `CATALOGNUMBER`, `BARCODE` | `TXXX` |
| `key` | `INITIALKEY` | `TKEY` |
| `date` | `DATE` | `TDRC` |
| `lyrics` | `LYRICS` | `USLT` |
| `track_number`, `track_total` | `TRACKNUMBER` ("3/12") | `TRCK` |
| `disc_number`, `disc_total` | `DISCNUMBER` ("1/2") | `TPOS` |
| `bpm` | `BPM` | `TBPM` |
| `replay_gain_*` | `REPLAYGAIN_TRACK_GAIN` and the three others | `TXXX` |

Rules:

1. An empty text or an empty `std::optional` means "no value".
2. When the file has more than one value for a text field, `read_tags()` joins them with "; ".
3. The other text tags of the file go into `extra`, as pairs of an upper-case property name and a value. A name with more than one value occurs more than one time.
4. `read_tags()` also reads `TRACKTOTAL`, `TOTALTRACKS`, `DISCTOTAL` and `TOTALDISCS`. `write_tags()` writes the totals in `TRACKNUMBER` and `DISCNUMBER` only, as "n/m", and removes the other total tags.
5. `write_tags()` writes decimal numbers with a point, in all locales. Gains have 2 decimals and " dB". Peaks have 6 decimals.
6. MP4 keeps the BPM as an integer, and keeps no picture type and no picture description. `read_tags()` gives `PictureType::front_cover` for MP4 cover art.

`key` is the text of the file, for example "8A", "Am" or "A minor". A later analysis library converts the notations.

## Pictures

`TrackTags::pictures` holds the attached pictures: the type (`PictureType`, the ID3v2 APIC types), the MIME type, the description and the bytes. `find_picture()` gives the first picture of a type. The library does not decode or check the image.

## Write

`write_tags()` opens the file and writes in place. Make a copy first when the original must stay.

Each field of `TrackTags` replaces the field in the file. An empty field removes the field. `WriteOptions` controls the other data:

| Option | Default | Effect |
| --- | --- | --- |
| `remove_other_tags` | `false` | When `true`, the text tags of the file that are not in `TrackTags` are removed. When `false`, they stay. A name in `extra` always replaces all the values of that name. |
| `write_pictures` | `true` | When `true`, the pictures of the file become `TrackTags::pictures`. When `false`, the pictures stay as they are. |

## Audio properties

`read_properties()` gives the length in milliseconds, the bit rate, the sample rate, the channel count and, for lossless formats, the sample size. The values come from the headers of the file. For some formats they are estimates. For exact values, decode the file with `dc_media`.

`read_file()` opens the file one time and gives the tags and the audio properties. A library scan uses it.

## Errors

| Code | Cause |
| --- | --- |
| `not_found` | The file does not exist. |
| `unsupported` | TagLib does not know the format, or the file is damaged. |
| `io` | The file is read-only, or TagLib cannot save it. |

## Not in this version

The DJ data that other programs keep in tags (cue points, loops and beat grids in `GEOB` frames and similar) comes in a later version. That work follows the clean-room rules in [contributing.md](../contributing.md).

## Build

vcpkg installs TagLib 2.3.1 with zlib. Without vcpkg (`DC_FETCH_DEPS=ON`), `FetchContent` gets TagLib 2.3.1 and its `utfcpp` submodule with `git` and builds a static library. TagLib uses zlib when CMake finds it. Without zlib, TagLib cannot read compressed ID3v2 frames, which are rare.

## Licence

TagLib has two licences: LGPL-2.1 or MPL-1.1. Read [licensing.md](../licensing.md).
