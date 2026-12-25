# dc_disc_jobs

`dc_disc_jobs` is layer 3 of core. It has the long tasks on the disc in a drive that more than one program uses. The tasks are the rip of an album, the writes of discs and the copy of a CD. The library uses `dc_cd` for the drive, `dc_media` for the encodes, `dc_tags` for the covers, `dc_net` for the online databases, `dc_dsp` for HDCD, `dc_fs` for the disc images and `dc_dvd` for the layer break of a DVD.

The library is in the build only when the build has FFmpeg (`DC_WITH_FFMPEG`) and the network (`DC_WITH_NET`).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/disc_jobs/disc.hpp` | `DiscInfo`, `read_disc` and `identify_disc`: the TOC, the disc IDs, the pregaps and the kind of a disc |
| `deckcast/disc_jobs/rip_session.hpp` | `RipJob`, `rip_album`, `RipSettings`, `RipEvents` and `RipReport` |
| `deckcast/disc_jobs/album.hpp` | `AlbumMetadata` from CD-TEXT or MusicBrainz, and the tags of a track |
| `deckcast/disc_jobs/gap_plan.hpp` | `GapMode` and `plan_track_files`: the sectors of the file of each track |
| `deckcast/disc_jobs/accuraterip_db.hpp` | `fetch_accuraterip` |
| `deckcast/disc_jobs/ctdb.hpp` | The CTDB lookup, the repair data and the submission |
| `deckcast/disc_jobs/drive_offset.hpp` | The read offset of a drive: the offset list, its cache file and the key discs |
| `deckcast/disc_jobs/karaoke.hpp` | `detect_cdg` and `rip_cdg`: the `.cdg` and `.mid` files of CD+G, CD+EG and CD+MIDI discs |
| `deckcast/disc_jobs/hdcd_scan.hpp` | `HdcdScan` and `write_hdcd_wav` |
| `deckcast/disc_jobs/cover_art.hpp` | The front cover: the download, the tags and the cover file |
| `deckcast/disc_jobs/cue_sheet.hpp` | `make_cue_sheet`: the CUE sheet of a rip with one file for each track |
| `deckcast/disc_jobs/wav_writer.hpp` | `WavWriter`: a WAV file of CD audio, written in parts |
| `deckcast/disc_jobs/burn_job.hpp` | `BurnJob`, `BurnSettings` and `NextDisc`: the base of the writes |
| `deckcast/disc_jobs/cue_burn.hpp` | `CueBurnJob` and `verify_cue`: an audio CD from a CUE sheet |
| `deckcast/disc_jobs/cue_plan.hpp` | `read_cue_burn`, `burn_stream` and `burn_subcode`: the layout and the audio of a CUE sheet |
| `deckcast/disc_jobs/data_burn.hpp` | `DataBurnJob`: a data image to a CD, DVD or BD |
| `deckcast/disc_jobs/image_burn.hpp` | `ImageBurnJob` and `burn_route`: a disc image to a CD |
| `deckcast/disc_jobs/cd_copy.hpp` | `CdCopyJob`, `CopyWriteJob` and `read_copy_image`: the copy of an audio CD |
| `deckcast/disc_jobs/disc_verify.hpp` | `verify_against` and `verify_log`: the comparison of an audio disc with its image |
| `deckcast/disc_jobs/data_verify.hpp` | `DataVerifier` and `DataVerify`: the comparison of data sectors |
| `deckcast/disc_jobs/dvd_layer_break.hpp` | `dvd_video_layer_break`: the layer break of a DVD-Video image |
| `deckcast/disc_jobs/demo_disc.hpp` | A demo disc with calculated audio, for a program with no drive and for tests |

## Rip an album

`RipJob` is a `Job` (see [Long tasks](base.md#long-tasks)). It reads the disc through a `cd::DiscReader`, so it does not know if the disc is in a drive or is emulated.

```cpp
auto disc = dc::disc_jobs::read_disc(drive);
dc::cd::DriveReader reader(drive, dc::disc_jobs::drive_has_c2(drive));
dc::disc_jobs::RipSettings settings;
settings.output_dir = "Music";
settings.program = "My Program 1.0";
const auto album = dc::disc_jobs::choose_album(disc.value(), {}, 0);
auto report = dc::disc_jobs::RipJob(reader, disc.value(), album, settings).run(control);
```

The job does these steps:

1. It plans the file of each selected track from the gap mode.
2. It rips each track securely into a WAV file. With `test_and_copy`, it reads each track two times and compares the CRCs.
3. It encodes each complete track in the background, while the next track rips.
4. It repairs the files with CTDB when an entry matches with errors and `ctdb_parity` is set. In this mode, the encodes wait for the repair.
5. It writes the cover, the CUE sheet and the log.

- The steps have the names "Testing track N", "Ripping track N" and "Encoding". The reads get the first 95 percent of the progress.
- `RipEvents` gives the progress of each track and of each encode.
- A cancel or a read failure removes the file of the track that was ripping. The complete tracks stay.
- `RipSettings::program` is the program name in the CUE sheet and the log. Set it in each program.
- The report is plain data. To put a rip into a catalog or a library, the program reads the report.

`rip_album()` does the same work with only a cancel flag.

## CD+G discs

`read_disc()` looks for graphics and MIDI data. When `DiscInfo::cdg` has a value, call `rip_cdg_files()` after the rip. It writes a `.cdg` or `.mid` file next to each audio file. It uses `DiscReader::read_raw()` with the sub-channel.

## Write discs

`BurnJob` is the base of the jobs that write discs. It is a `Job`. It checks the settings, asks for each next disc, divides the progress between the copies and starts the verifications. A subclass gives three functions:

| Function | Use |
| --- | --- |
| `prepare()` | Opens the data and checks it before the first write |
| `write_copy()` | Writes one disc |
| `verify_copy()` | Compares the disc with the data and puts the result in the report |

| Job | Input | Disc |
| --- | --- | --- |
| `CueBurnJob` | A CUE sheet with audio files or BIN files | CD |
| `DataBurnJob` | A data image (`.iso` or `.udf`) | CD, DVD or BD |
| `ImageBurnJob` | A disc image with its sessions and tracks | CD |
| `CopyWriteJob` | The image of a disc from `read_copy_image()` | CD |

`burn_route()` tells which job writes a file.

```cpp
dc::disc_jobs::CueBurnSettings settings;
settings.copies = 2;
settings.verify = true;
auto report = dc::disc_jobs::CueBurnJob(drive, "album.cue", settings, ask_for_disc).run(control);
```

- The job opens the tray before it calls `NextDisc`. When `NextDisc` gives false, the job stops the copies without an error. The report then has `stopped`.
- A disc that is not the same in the verification is not an error. Read `verified` in the report.
- With `test_write`, the drive writes nothing and the job does no verification.
- A cancel during a write leaves a CD-R that cannot be used.

`CdCopyJob` copies an audio CD with one drive or two drives. It reads the disc securely to an image in `temp_dir`, writes the copies and removes the image. The copy has the pregaps, the indexes, the ISRCs, the CD-TEXT and the CD+G data of the disc.

## Source files of the rip

| Source file | Contents |
| --- | --- |
| `rip_session.cpp` | `RipJob` and its steps |
| `rip_files.cpp` | Sends the audio to the track files, and reads it again for a repair |
| `rip_repair.cpp` | The CTDB repair and the CTDB submission |
| `track_encoder.cpp` | The encodes of the track files and of the decoded HDCD files |
| `rip_log_lines.cpp` | The lines that the rip adds to the log |

## Benchmarks

`dc_disc_jobs_bench` has these benchmarks:

- `BM_PlanTrackFiles99Tracks`: plan the files of a disc with 99 tracks.
- `BM_WavWriter10Seconds`: write 10 seconds of audio in blocks of 16 sectors.
- `BM_HdcdScan10Seconds` and `BM_WriteHdcdWav10Seconds`: find and decode HDCD in 10 seconds of audio.
- `BM_RipAlbum10Seconds`: rip three tracks from an emulated disc to WAV (0), to FLAC (1) and to WAV with test and copy (2).
- `BM_RipCdgMinute` and `BM_RipMidiMinute`: write the `.cdg` and `.mid` files of one minute of a disc.
- `BM_CueBurnStream30Seconds` and `BM_CueBurnCdg30Seconds`: give the audio and the CD+G data of a CUE sheet to the writer.
- `BM_CopyImage10Seconds`: read a disc to the image of a copy.
- `BM_VerifyDisc10Seconds`: compare an audio disc with its image.
- `BM_BurnDataImage16MiB`: write a data image to an emulated DVD+R.
- `BM_BurnDiscImage16MiB`: write a disc image to an emulated CD-R and verify it.
