# dc_cd

`dc_cd` is layer 3 of core. It reads audio CDs: the SCSI Multimedia Commands (MMC) for CD drives, drive access, the table of contents (TOC), the Q sub-channel, CD-TEXT, disc IDs, AccurateRip, CRCs, secure ripping and the rip log. It uses `dc_base` and no other library.

Drive access works on Linux (SG_IO) and Windows (SCSI pass-through). macOS (IOKit) is not done yet: there, `open_scsi_transport()` fails with `unsupported`. Disc writing comes later in Phase 3.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/cd/mmc.hpp` | `Cdb`, the command builders (`test_unit_ready_cdb`, `inquiry_cdb`, `request_sense_cdb`, `read_toc_cdb`, `read_cd_cdb`, `set_cd_speed_cdb`, `eject_cdb`), `parse_inquiry`, `parse_sense`, `msf_to_lba` and the sector sizes |
| `deckcast/cd/toc.hpp` | `TocTrack`, `Toc`, `parse_toc` and `parse_full_toc` |
| `deckcast/cd/subchannel.hpp` | `QSubchannel`, `decode_q` and `q_from_raw` |
| `deckcast/cd/cdtext.hpp` | `CdText`, `CdTextBlock`, `CdTextEntry` and `parse_cd_text` |
| `deckcast/cd/accuraterip.hpp` | `freedb_disc_id`, `AccurateRipId`, `accuraterip_disc_id`, `AccurateRipChecksum`, `parse_accuraterip` and `match_accuraterip` |
| `deckcast/cd/crc.hpp` | `Crc32`, `Crc32SkipZero` and `crc16_ccitt` |
| `deckcast/cd/drive.hpp` | `ScsiTransport`, `ScsiStatus`, `open_scsi_transport`, `list_cd_drives` and `Drive` |
| `deckcast/cd/ripper.hpp` | `SectorReader`, `DriveSectorReader`, `RipOptions`, `TrackRip` and `rip_track` |
| `deckcast/cd/rip_log.hpp` | `RipLog`, `RipLogTrack`, `format_msf` and `format_rip_log` |

Drive access and ripping are not for the audio thread. Use a worker thread. One `Drive` must be used by one thread at a time.

## Addresses

Core uses the logical block address (LBA) for sectors. LBA 0 is MSF 00:02:00, so the first track usually starts at LBA 0. One sector holds 2352 bytes of audio: 588 stereo samples of 16 bits. There are 75 sectors in one second.

The MusicBrainz disc ID of `dc_net` uses offsets that include the lead-in of 150 sectors. Add 150 to each LBA when you make a `dc::net::DiscToc` from a `Toc`.

## Commands

The command builders make the command block (CDB) only. The drive back ends of the next part send it. `read_cd_cdb()` asks for CD-DA user data. It can add C2 error pointers (294 bytes, or 296 bytes with the block error byte) and sub-channel data (96 raw bytes, or 16 bytes of formatted Q) after each sector. `read_cd_sector_size()` gives the size of each sector in the response.

## Drives

`ScsiTransport` sends one SCSI command and gives the SCSI status and the sense data. Each system has one implementation:

| System | Implementation | Device name |
| --- | --- | --- |
| Linux | The `SG_IO` ioctl on `/dev/sr*` | `/dev/sr0` |
| Windows | `IOCTL_SCSI_PASS_THROUGH_DIRECT` (SPTI) | `D:` |
| Other | None: `unsupported` | |

On Linux, the user must have read access to the device, usually through the `cdrom` or `optical` group. On Windows, SPTI on a CD drive needs no administrator rights.

`list_cd_drives()` gives the device names. `Drive` sends the MMC commands and decodes the responses:

- `identity()`, `ready()`, `read_toc()`, `read_full_toc()`, `read_best_toc()`, `read_cd_text()`, `read_audio()`, `set_speed()` and `eject()`.
- A command that the drive refuses gives an error with the sense key, ASC and ASCQ in the message. No disc (ASC 3Ah) gives `not_found`. An illegal request gives `unsupported`. Not ready and unit attention give `conflict`, because a retry can succeed. Other errors, such as a medium error, give `io`.
- `read_best_toc()` uses the full TOC when the drive gives it, and otherwise format 0.

## Secure ripping

`rip_track()` rips one audio track. It reads through a `SectorReader`: `DriveSectorReader` for a drive, or another reader, for example an emulated disc in tests.

For each batch of sectors (`batch_sectors`, 16 by default):

1. Read the batch. When the read fails, read the sectors one at a time.
2. Read the sectors again, until `min_reads` reads of each sector (2 by default) give the same bytes. Before each repeated read, read one sector at least 2000 sectors away, so that the drive reads from the disc and not from its cache (`defeat_cache`).
3. When the reader gives C2 error pointers (`use_c2`), a read with a C2 error does not count. Without C2, two equal wrong reads can pass.
4. After `max_reads` reads (16 by default), use the result that most reads gave, and add the sector to `suspicious`. A sector with no good read is silence.

The read offset correction (`read_offset`) is in samples, with the sign of the AccurateRip drive offset list. The rip of a track starts at its first sector plus the offset. Audio before LBA 0 or after the audio lead-out is silence: core does not read the lead-in or the lead-out ("overread").

A track includes the pregap of the next track ("gaps appended"). `TrackRip` gives the CRC-32, the CRC-32 without zero samples, the AccurateRip v1 and v2 checksums, the peak level, the extra reads and the suspicious sectors. Compare the checksums with the AccurateRip database with `match_accuraterip()`.

## Rip log

`format_rip_log()` writes a plain text log: the program, the drive, the settings, the TOC, the AccurateRip disc identity, the result of each track and a summary. The format is DeckCast's own. It does not copy the log format of another ripper.

## TOC

`parse_toc()` reads READ TOC format 0. This format has no session numbers. When the last track is a data track after audio tracks, it is the second session of an enhanced CD (CD-Extra). The audio then ends 11400 sectors before the data track. When the first track is a data track, the disc is a mixed-mode disc with one session.

`parse_full_toc()` reads READ TOC format 2. It gives the session of each track and the lead-out of each session (point A2h). Use it when the drive supports it, because it does not need the 11400-sector rule.

`Toc::audio_leadout()` gives the end of the audio. The AccurateRip disc ID uses it.

## Q sub-channel

`decode_q()` decodes the 12 bytes of the Q sub-channel of one sector. It checks the CRC-16 first. The kinds are:

| ADR | Kind | Fields |
| --- | --- | --- |
| 1 | `position` | Track, index (0 is the pregap), relative frames and absolute LBA |
| 2 | `catalog` | The 13 digits of the media catalogue number (EAN or UPC) |
| 3 | `isrc` | The 12 characters of the ISRC |

A ripper finds the pregaps and index marks from the position frames, and the ISRCs and the catalogue number from the other frames. `q_from_raw()` takes the Q bits out of 96 bytes of raw sub-channel data.

## CD-TEXT

`parse_cd_text()` reads READ TOC format 5. It skips packs with a bad CRC and counts them in `bad_packs`. Text in ISO 8859-1 becomes UTF-8. Blocks with double-byte characters (MS-JIS) are skipped. A TAB in place of text means the text of the previous track. Pack type 8Eh gives the UPC or EAN of the album and the ISRC of each track.

## Disc IDs

`freedb_disc_id()` uses every track, data tracks too:

1. For each track, add the digits of its start time in whole seconds (LBA plus 150, divided by 75).
2. Take the length of the disc in seconds: the lead-out time minus the time of the first track.
3. The ID is (digit sum modulo 255) shifted left 24 bits, the length shifted left 8 bits, and the track count.

`accuraterip_disc_id()` uses only the audio tracks and the audio lead-out:

- `id1` is the sum of the track LBAs and the lead-out LBA.
- `id2` is the sum of each LBA (1 when the LBA is 0) times its track number, and the lead-out LBA times the track count plus 1.

`AccurateRipId::url()` gives the URL of the database file: `http://www.accuraterip.com/accuraterip/<a>/<b>/<c>/dBAR-<nnn>-<id1>-<id2>-<freedb>.bin`. The folders `a`, `b` and `c` are the last, second-last and third-last hexadecimal digit of `id1`. The IDs are 8 lowercase hexadecimal digits.

## AccurateRip checksums

`AccurateRipChecksum` calculates the v1 and v2 checksums of one track. Give it the audio with the read offset corrected.

- Each sample is 4 bytes, read as one little-endian 32-bit value (left channel in the low 16 bits).
- The multiplier is the position of the sample in the track, from 1.
- For the first track of the disc, samples 1 to 2939 are not counted. For the last track, the last 2940 samples are not counted.
- v1 is the sum of the low 32 bits of each product. v2 is v1 plus the sum of the high 32 bits of each product. Both wrap at 32 bits.

`parse_accuraterip()` reads a database file. A file has one or more entries, one for each pressing. Each entry has a 13-byte header (track count, `id1`, `id2` and the freedb ID, little-endian) and 9 bytes for each track (confidence, checksum, checksum of frame 450). The file does not tell if a checksum is v1 or v2, so `match_accuraterip()` compares both.

## CRCs

`Crc32` is the CRC-32 of zlib. Rip logs give it for the audio of each track ("copy CRC"). `Crc32SkipZero` skips the 16-bit samples that are zero. `crc16_ccitt()` is the CRC of the Q sub-channel and of CD-TEXT packs; the disc stores it inverted.

## Sources

The implementation follows public documents. No code was copied.

- MMC and SPC command sets: the public drafts of T10 (MMC-3, MMC-6 and SPC-3).
- Q sub-channel and CD-TEXT layout: the public descriptions of the Red Book data (IEC 60908) in the MMC drafts, and the CD-TEXT annex of MMC-3.
- AccurateRip checksums, disc IDs, URL and file format: the AccurateRip page of the Hydrogenaudio wiki (https://wiki.hydrogenaudio.org/index.php?title=AccurateRip) and the public source code of whipper and ARver, read for the algorithm only.
- freedb disc ID: the CDDB disc ID description of freedb.

## Tests

The tests make drive responses byte by byte (`libs/cd/tests/cd_test_util.hpp`). They need no drive. `libs/cd/tests/emulated_disc.hpp` emulates a disc with sectors that give wrong reads, C2 errors or read failures a set number of times. The drive tests use it behind an emulated SCSI transport. The ripper tests check the offset correction, silence at the edges of the disc, re-reads, C2 errors, suspicious sectors and read failures. The disc ID tests use the six-track example disc of the MusicBrainz documentation. The checksum tests compare with a slow reference loop, and check the edges of the disc and updates in parts of any size.

## Benchmarks

`dc_cd_bench` measures the AccurateRip checksums and the CRC-32 of one second of audio, the decoding of the Q sub-channel of 75 sectors, and a secure rip of 10 s of an emulated disc.
