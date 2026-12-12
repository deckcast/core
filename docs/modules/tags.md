# dc_tags

`dc_tags` is layer 3 of core. It reads and writes the metadata tags of audio files. It uses `dc_base`. TagLib does the work. TagLib is a private dependency: the public header does not include TagLib headers.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/tags/tags.hpp` | `TrackTags`, `Picture`, `AudioProperties`, `FileTags`, `WriteOptions`, `read_tags`, `read_properties`, `read_file`, `write_tags` and `is_supported_extension` |
| `deckcast/tags/serato.hpp` | `SeratoData`, `SeratoCue`, `SeratoLoop`, `SeratoGridMarker`, `read_serato_data`, and the codecs of the two Serato tags |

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
| `parse` | `read_serato_data()` only: a Serato tag of the file is damaged. |
| `io` | The file is read-only, or TagLib cannot save it. |

## Serato DJ data

Serato DJ keeps the DJ data of a track in the tags of the audio file. `read_serato_data()` reads this data. It does not change the file. dc_exchange reads the cue points of rekordbox from its XML export, because rekordbox does not keep them in tags.

The format is from the public serato-tags notes: https://github.com/Holzhaus/serato-tags (MIT). The code does not use Serato software or Serato data files. Refer to [contributing.md](../contributing.md), rule 6.

| Data | Field | Tag |
| --- | --- | --- |
| Hot cues: pad, position, colour and name | `cues` | Markers2 |
| Saved loops: slot, start, end, colour, lock and name | `loops` | Markers2 |
| Track colour | `track_color` | Markers2 |
| Beat grid lock | `beat_grid_locked` | Markers2 |
| Beat grid markers and tempo | `beat_grid` | BeatGrid |

Where the tags are:

| Format | Markers2 | BeatGrid |
| --- | --- | --- |
| MP3, WAV and AIFF | ID3v2 `GEOB` frame "Serato Markers2" | ID3v2 `GEOB` frame "Serato BeatGrid" |
| FLAC | Vorbis comment `SERATO_MARKERS_V2` | Vorbis comment `SERATO_BEATGRID` |
| M4A | Atom `----:com.serato.dj:markersv2` | Atom `----:com.serato.dj:beatgrid` |

Rules:

1. Positions are in milliseconds from the start of the track. Beat grid positions are in seconds.
2. Colours are 0xRRGGBB, as in the tag. Serato shows the track colour in the library column with a different value. Refer to the colour notes of serato-tags.
3. In a beat grid, each marker except the last gives the number of beats to the next marker. The last marker gives the tempo to the end. `serato_grid_bpm()` gives the tempo at a marker.
4. Entries of other kinds in Markers2, for example Flip, are skipped.
5. For a file with no Serato tags, and for formats that are not in the table (for example Ogg), `read_serato_data()` gives empty data. `has_markers` tells if the file has the Markers2 tag.
6. `encode_serato_markers2()` and `encode_serato_beatgrid()` make tag content for tests and for a later write function.

Not in this version:

- Write of the Serato tags to a file.
- The older "Serato Markers_" tag. Serato reads it before Markers2, but the public notes do not fully document it.
- The Overview, Analysis, Autotags and Offsets tags.
- The Ogg Vorbis format of the Serato tags.

## Build

vcpkg installs TagLib 2.3.1 with zlib. Without vcpkg (`DC_FETCH_DEPS=ON`), `FetchContent` gets TagLib 2.3.1 and its `utfcpp` submodule with `git` and builds a static library. TagLib uses zlib when CMake finds it. Without zlib, TagLib cannot read compressed ID3v2 frames, which are rare.

## Licence

TagLib has two licences: LGPL-2.1 or MPL-1.1. Read [licensing.md](../licensing.md).
