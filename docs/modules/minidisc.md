# dc_minidisc

`dc_minidisc` is layer 3 of core. It has the data of MiniDisc mastering and ripping: the disc title with its groups, half-width titles, the UTOC (user table of contents), the track layout of a planned disc, AEA files (ATRAC1) and the NetMD USB protocol of Sony recorders. It uses `dc_base` and no other library.

The clean-room description is `dub/clean-room/minidisc-format.md` in the project files. It comes from the public NetMD notes, the public MiniDisc TOC notes, the AV/C general specification and a study of the SonicStage 4.3 NetMD files. Do not read the source code of other MiniDisc programs.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/minidisc/titles.hpp` | `Group`, `DiscTitle`, `parse_disc_title`, `format_disc_title`, `validate_groups`, `half_width`, `is_half_width`, `title_cells`, `TitleBudget` and `title_budget` |
| `deckcast/minidisc/utoc.hpp` | `DiscAddress`, `pack_address`, `unpack_address`, `address_from_linear`, `Fragment`, `RecordDate`, `UtocTrack`, `Utoc`, `parse_utoc0`, `parse_utoc1`, `parse_utoc2`, `parse_utoc`, `make_utoc0`, `make_utoc1` and `make_utoc2` |
| `deckcast/minidisc/layout.hpp` | `Mode`, `time_factor`, `samples_per_cluster`, `clusters_for`, `disc_clusters`, `capacity_samples`, `PlannedTrack`, `PlanOptions`, `DiscPlan` and `plan_disc` |
| `deckcast/minidisc/aea.hpp` | `AeaHeader`, `parse_aea_header`, `make_aea_header`, `AeaFile`, `read_aea` and `write_aea` |
| `deckcast/minidisc/des.hpp` | `Des` (DES, FIPS 46-3, with ECB and CBC) and `retail_mac` (ISO/IEC 9797-1, MAC algorithm 3), for the NetMD download |
| `deckcast/minidisc/netmd_keys.hpp` | `netmd_key`: the keys of the NetMD download, built in from `DC_NETMD_KEY_FILE` (see [building.md](../building.md)) |
| `deckcast/minidisc/netmd.hpp` | `NetmdModel`, `netmd_models`, `find_netmd_model`, `UsbControl`, `Ctype`, `Response`, the frame builders, `NetmdTime`, `TrackEncoding`, `NetmdOptions` and `NetmdDevice` |
| `deckcast/minidisc/netmd_download.hpp` | The NetMD download: `DownloadKeys`, `load_download_keys`, `built_in_download_keys`, the secure frame builders, `session_key`, `WireTrack`, `make_pcm_track`, `make_atrac3_track`, `BulkStream` and `download_track` |

## Titles and groups

A NetMD device keeps the groups in the disc title, in the form `0;Disc title//1-5;Group one//6-8;Group two//`. Track numbers in this text start at 1. `parse_disc_title` and `format_disc_title` change between this text and a `DiscTitle`.

The UTOC keeps half-width titles in cells of 7 characters. A disc has 255 cells for the disc title, the group text and all track titles. `half_width` changes UTF-8 text to printable ASCII: letters with accents become the letter without the accent, and other characters become `?`.

## Track layout

A track uses whole clusters, because recording starts on a cluster boundary. One cluster holds 90112 samples (2.04 seconds) of SP stereo, two times more in SP mono and LP2, and four times more in LP4. `plan_disc` gives the clusters of each track, the half-width titles, the group text and the title cells, and tells if the plan fits on the disc. Get the free clusters from the device when you can. `disc_clusters` gives an estimate for a blank disc.

## NetMD

`NetmdDevice` sends AV/C frames to the MiniDisc subunit (`18`) through a `UsbControl`: request `80` sends a frame, request `01` polls for the reply length, and request `81` reads the reply. It reads and writes titles, reads the track count, the track lengths and the encodings, erases and moves tracks, and controls playback. Each track number in the NetMD API starts at 0.

The platform USB code is not in this version. The tests use an emulated device (`tests/emulated_netmd.hpp`).

## NetMD download

`download_track` sends one new track to the device in one secure session. The steps are: end an old session, Acquire, start the session, send the key data (EKB), exchange the nonces, make the session key, send the content id and the KEK, send the track command and the encrypted audio on bulk endpoint `02`, write the title, confirm the track, end the session and Release. The session ends also when a step fails. The clean-room description is `dub/clean-room/netmd-download.md` in the project files.

The audio goes to the device in one of two forms:

- SP: 16-bit stereo PCM at 44100 Hz. `make_pcm_track` changes the samples to big-endian. The device encodes the PCM to ATRAC1.
- LP2 and LP4: ATRAC3 frames that are already encoded (the `data` chunk of an ATRAC3 WAV file). Use `make_atrac3_track`.

Both functions add zero bytes to the end of the audio, to make whole wire frames. `BulkStream` encrypts the audio with DES-CBC as one chain, in parts of any size that is a multiple of 8 bytes.

The keys are not in the source tree. The build reads them from a key file (`DC_NETMD_KEY_FILE`, see [building.md](../building.md#netmd-download-keys)). `built_in_download_keys` gives them, or fails with `unsupported` in a build without keys. Errors do not show key values. The tests use dummy keys and an emulated device that decrypts the audio again.

These items are not tested on a device: SP mono (disc format `04` with stereo PCM), the `2B` command, and the use of the alternative EKB. Upload from the device (MZ-RH1) is not in this library.

Some replies are known only from one source, and no real device was tested: the track length (four BCD bytes at the end of the reply), the codes of LP4 and the full-width title descriptor. Test them on a device before a release.

Use a `NetmdDevice` from one thread at a time. A command can wait for some seconds. Do not use it on the audio thread.

## Benchmarks

`dc_minidisc_bench` measures the read and the write of the UTOC of a disc with 100 tracks, a plan of 255 tracks with UTF-8 titles, the read of 50 track titles from the emulated device, DES-CBC on 1 MiB (the cipher of the download), the preparation of 10 seconds of PCM for the wire, and a download of 10 seconds of PCM to the emulated device.
