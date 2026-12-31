# dc_cd

`dc_cd` is layer 3 of core. It reads and writes audio CDs: the SCSI Multimedia Commands (MMC) for CD drives, drive access, the table of contents (TOC), the Q sub-channel, CD-TEXT, disc IDs, AccurateRip, the read offset of a drive, CRCs, secure ripping, the rip log, disc-at-once and track-at-once writing, the read-back verification of a written disc, disc copies, the CUETools database (CTDB) checksums, repair and submission, raw sectors of any type, the disc type (CD-i and CD-ROM XA) and CD+G, CD+EG and CD+MIDI in the R-W sub-channel, and DDP filesets for CD replication. It uses `dc_base` and no other library.

Drive access works on Linux (SG_IO), Windows (SCSI pass-through) and macOS (the SCSITask user client of IOKit). Disc writing uses the same transports.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/cd/mmc.hpp` | `Cdb`, the command builders (`test_unit_ready_cdb`, `inquiry_cdb`, `request_sense_cdb`, `read_toc_cdb`, `read_cd_cdb`, `read_cd_raw_cdb`, `set_cd_speed_cdb`, `eject_cdb`, and for writing `mode_sense10_cdb`, `mode_select10_cdb`, `send_cue_sheet_cdb`, `write10_cdb`, `synchronize_cache_cdb`, `read_disc_information_cdb`, `blank_cdb`, `read_track_information_cdb`, `close_track_session_cdb`), `parse_inquiry`, `parse_sense`, `parse_disc_information`, `parse_track_information`, `apply_write_parameters`, `read_disc_structure_cdb`, `send_disc_structure_cdb`, `parse_physical_format`, `parse_layer_boundary`, `layer_boundary_list`, `takes_layer_break`, `msf_to_lba`, `atip_msf_to_lba` and the sector sizes |
| `deckcast/cd/toc.hpp` | `TocTrack`, `DiscType`, `Toc`, `SessionInfo`, `parse_toc`, `parse_full_toc`, `parse_session_info` and `format_sector_time` |
| `deckcast/cd/cdg.hpp` | `RwLayout`, `channels_to_symbols`, `symbols_to_channels`, `RwDecoder`, `decode_rw`, `encode_rw`, `RwDetection` and `detect_rw_layout`. It also gives the names of `deckcast/formats/cdg.hpp` in `dc::cd` |
| `deckcast/cd/subcode_modes.hpp` | `SubcodeScan`, `scan_subcode`, `subcode_kind`, `MidiByte`, `midi_pack_bytes`, `make_midi_pack`, `extract_midi`, `midi_to_smf`, `pack_midi`, `midi_window_peak`, `SubcodeColor` and `CdgScreen` |
| `deckcast/cd/subchannel.hpp` | `QSubchannel`, `decode_q` and `q_from_raw` |
| `deckcast/cd/cdtext.hpp` | `CdText`, `CdTextBlock`, `CdTextEntry`, `parse_cd_text`, `encode_cd_text` and `cd_text_lead_in` |
| `deckcast/cd/accuraterip.hpp` | `freedb_disc_id`, `AccurateRipId`, `accuraterip_disc_id`, `AccurateRipChecksum`, `parse_accuraterip` and `match_accuraterip` |
| `deckcast/cd/crc.hpp` | `Crc32SkipZero`, and `Crc32`, `crc16_ccitt` and `Md5` from `deckcast/base/hash.hpp` with the names of `dc_cd` |
| `deckcast/cd/ctdb.hpp` | `CtdbEntry`, `CtdbData`, `ctdb_toc`, `ctdb_lookup_url`, `parse_ctdb_response`, `CtdbTrackMatch`, `CtdbAccumulator`, the repair (`CtdbCheck`, `CtdbRepair`, `CtdbFix`, `ctdb_parity_bytes`) and the submission (`CtdbSubmitInfo`, `CtdbSubmission`, `ctdb_submit_url`, `ctdb_reduce_submission`, `ctdb_submit_body`, `parse_ctdb_submit_response`) |
| `deckcast/cd/drive.hpp` | `ScsiTransport`, `ScsiStatus`, `open_scsi_transport`, `list_cd_drives` and `Drive` |
| `deckcast/cd/drive_tools.hpp` | The drive tools: `rezero`, `lock_tray`, `synchronize_cache`, `close_disc`, `read_profiles`, `read_capabilities`, `read_region`, `set_region`, `read_format_capacities` and `format_bd_re`, with their command builders and parsers |
| `deckcast/cd/dvd_frame.hpp` | `DvdFrameId`, `parse_dvd_frame_id`, `dvd_edc` and `decode_nintendo_block` |
| `deckcast/cd/game_disc.hpp` | `GameDiscKind`, `GameDisc`, `XboxSecurity`, `parse_xbox_security` and `open_game_disc` |
| `deckcast/cd/disc_reader.hpp` | `DiscReader`, `DriveReader` and `ReaderDpmProbe` |
| `deckcast/cd/ripper.hpp` | `RipOptions`, `TrackRip` and `rip_track` |
| `deckcast/cd/offset.hpp` | The read offset of a drive: `frame_checksum`, `find_read_offsets`, `detect_read_offset`, `merge_offset_votes`, `OffsetFinder`, and the AccurateRip drive offset list (`accuraterip_drive_name`, `drive_offsets_url`, `parse_drive_offsets`, `find_drive_offset`) |
| `deckcast/cd/rip_log.hpp` | `RipLog`, `RipLogTrack`, `format_msf` and `format_rip_log` |
| `deckcast/cd/burn.hpp` | `BurnTrack`, `DiscLayout`, `validate_layout`, `make_cue_sheet`, `BurnOptions`, `write_disc`, `validate_tao_layout`, `write_disc_tao` and `blank_disc` |
| `deckcast/cd/data_burn.hpp` | `WriteModel`, `write_model`, `DataWriteMode`, `DataBurnOptions`, `DataBurnReport`, `balanced_layer_break` and `write_data_disc`: data discs (2048-byte sectors) on CD, DVD and BD media |
| `deckcast/cd/image_burn.hpp` | `SectorForm`, `RawTrack`, `RawSession`, `RawDiscLayout`, `ImageBurnOptions`, `validate_raw_layout`, `make_session_cue_sheet` and `write_image_disc`: disc images with audio, Mode 1 and Mode 2 tracks in one or more sessions, session at once |
| `deckcast/cd/copy.hpp` | `QSource`, `drive_q_source`, `ScanOptions`, `scan_layout`, `DiscRip`, `rip_disc`, `CopyOptions`, `CopyReport` and `copy_disc` |
| `deckcast/cd/pq_sheet.hpp` | `format_pq_sheet`, `format_pq_csv`, `format_absolute_msf` and `format_length_msf` |
| `deckcast/cd/ddp.hpp` | `DdpWriteOptions`, `DdpPq`, `DdpImage`, `DdpChecksum`, `make_ddp_id`, `make_ddp_pq`, `parse_ddp_pq`, `write_ddp`, `read_ddp`, `ddp_audio_source` and `verify_ddp_checksums` |
| `deckcast/cd/verify.hpp` | `VerifyOptions`, `TrackVerify`, `VerifyReport` and `verify_disc` |
| `deckcast/cd/dpm.hpp` | `DpmProbe`, `DriveDpmProbe`, `DpmSettings`, `DpmMeasurement`, `find_rotation_period` and `measure_dpm`: the angles of the sectors of a disc from timed reads. The data (`DpmData` and its file) is in `deckcast/formats/dpm.hpp` |

Drive access and ripping are not for the audio thread. Use a worker thread. One `Drive` must be used by one thread at a time.

## Addresses

Core uses the logical block address (LBA) for sectors. LBA 0 is MSF 00:02:00, so the first track usually starts at LBA 0. One sector holds 2352 bytes of audio: 588 stereo samples of 16 bits. There are 75 sectors in one second.

The MusicBrainz disc ID of `dc_net` uses offsets that include the lead-in of 150 sectors. Add 150 to each LBA when you make a `dc::net::DiscToc` from a `Toc`.

## Commands

The command builders make the command block (CDB) only. The drive back ends of the next part send it. `read_cd_cdb()` asks for CD-DA user data. It can add C2 error pointers (294 bytes, or 296 bytes with the block error byte) and sub-channel data (96 raw bytes, or 16 bytes of formatted Q) after each sector. `read_cd_sector_size()` gives the size of each sector in the response.

`read_cd_raw_cdb()` asks for the full 2352 bytes of each sector, of any sector type: audio, mode 1, mode 2 form 1 or form 2 (CD-i and CD-ROM XA). It sets the expected sector type to 0 and the field flags to F8h (sync, all headers, user data and EDC/ECC). It can add the sub-channel data: 96 raw P-W bytes (`SubchannelMode::raw`), 16 bytes of Q, or 96 bytes of R-W that the drive de-interleaves and corrects (`SubchannelMode::rw`). Not all drives support `rw`. `Drive::read_raw()` sends this command. Use it for a disc image (BIN and CUE) and for CD+G.

## Drives

`ScsiTransport` sends one SCSI command and gives the SCSI status and the sense data. Each system has one implementation:

| System | Implementation | Device name |
| --- | --- | --- |
| Linux | The `SG_IO` ioctl on `/dev/sr*` | `/dev/sr0` |
| Windows | `IOCTL_SCSI_PASS_THROUGH_DIRECT` (SPTI) | `D:` |
| macOS | The MMC and SCSITask user client of IOKit (`SCSITaskLib.h`) | `iokit:0x100000a3c`, or the disc's BSD name, such as `disk4` |
| Other | None: `unsupported` | |

On Linux, the user must have read access to the device, usually through the `cdrom` or `optical` group. On Windows, SPTI on a CD drive needs no administrator rights.

On macOS, `list_cd_drives()` gives the authoring devices of the IOKit registry (the drives that have the `SCSITaskDeviceCategory` property `SCSITaskAuthoringDevice`). The name is `iokit:` and the registry entry ID in hex. The ID stays the same while the drive is connected. A drive without a disc has a name too, so you can write to a blank disc. `open_scsi_transport()` also accepts the BSD name of the disc (`disk4`, `/dev/disk4` or `/dev/rdisk4`) and finds the drive above it in the registry.

macOS mounts an audio CD as a volume, and a program can get exclusive access to the drive only when no volume of the disc is mounted. Thus `open_scsi_transport()` on macOS does these steps:

1. It unmounts all volumes of the disc through Disk Arbitration. A disc with no mounted volume, or a drive with no disc, is not an error.
2. It gets exclusive access to the drive (`ObtainExclusiveAccess`). Until the transport is released, other programs, the Finder included, cannot use the drive.
3. When the transport is released, it releases exclusive access and mounts the disc again, if it unmounted it.

If another program does not let the disc unmount, or holds the drive, the open fails with `conflict`. The user needs no administrator rights.

`list_cd_drives()` gives the device names. `Drive` sends the MMC commands and decodes the responses:

- `identity()`, `ready()`, `read_toc()`, `read_full_toc()`, `read_best_toc()`, `read_session_info()` (READ TOC format 1: the start of the last session, for a new session of a multisession disc), `read_cd_text()`, `read_audio()`, `set_speed()` and `eject()`.
- A command that the drive refuses gives an error with the sense key, ASC and ASCQ in the message. No disc (ASC 3Ah) gives `not_found`. An illegal request gives `unsupported`. Not ready and unit attention give `conflict`, because a retry can succeed. Other errors, such as a medium error, give `io`.
- `read_best_toc()` uses the full TOC when the drive gives it, and otherwise format 0.

## Disc readers

A task reads the sectors of a disc through `DiscReader`. `DriveReader` reads the disc in a drive. An emulated disc in a test is also a `DiscReader`. A subclass overrides only the reads that it can do. The other reads fail with `unsupported`.

| Function | Bytes for each sector | `DriveReader` sends |
| --- | --- | --- |
| `read()` | 2352 of audio, and 294 of C2 pointers | READ CD |
| `read_raw()` | 2352 of any sector type, and 96 of the sub-channel | READ CD |
| `read_data()` | 2048 | READ (10), 32 sectors at most |

- `defeat_cache()` and `defeat_raw_cache()` make the next read come from the disc. `DriveReader` reads a sector that is far away.
- `ReaderDpmProbe` measures the data position of a disc through a `DiscReader`.
- `SectorReader` and `DriveSectorReader` are the old names of the two classes. Use the new names in new code.

## Game discs

A usual drive cannot read all game discs with READ. `open_game_disc()` finds the discs that need other commands and gives a `DiscReader`, so a task reads them as it reads a DVD. It gives no value for each other disc and drive.

| Disc | Drive | How the reader gets the sectors |
| --- | --- | --- |
| Xbox, Xbox 360 | A TSSTcorp or Samsung drive with the Kreon firmware, such as SH-D162C, SH-D163A or TS-H353A | The firmware shows only the video part of the disc. A vendor command changes the lock state, and then READ (10) gives all sectors |
| GameCube, Wii | LG GDR-8082N, GDR-8161B, GDR-8162B, GDR-8163B or GDR-8164B | The drive cannot remove the scramble of the disc, so READ fails. The reader gets the raw frames from the cache of the drive, and removes the scramble |

- **Only for these drives.** The function reads the name of the drive first. A different drive gets no vendor command. A CD also gets none.
- **Protected sectors.** Some sectors of an Xbox disc have no data that a drive can read. The security sector has a table of them. The reader gives zeros for these sectors and does not read them. `GameDisc::blank` has the list. When the drive does not give the table, `GameDisc::note` has a text for the user, and these sectors are read errors.
- **Lock state.** The reader locks a Kreon drive again when it closes.
- **Raw frames.** A frame has 2064 bytes: the sector number, 2048 bytes of data, and an error detection code (EDC). The reader examines the sector number and the EDC of each frame. It loads a bad block again, five times at most.
- **Scramble values.** GameCube and Wii discs use other scramble values than a DVD. `decode_nintendo_block()` finds the value of each block from the EDC. The scramble and the EDC are linear, so 15 equations give the value. A search of all 32767 values is not necessary.
- **Two layers.** A Wii disc with two layers needs the size of the first layer from the drive.

`read_data()` of `DriveReader` is sufficient for PlayStation 2 DVDs, for the BD of a PlayStation 3 in a BD drive, and for all CD systems. No PC drive can read a PSP UMD or a Wii U disc. A Dreamcast GD-ROM gives only its first session, because the drive does not find the high-density area.

## Secure ripping

`rip_track()` rips one audio track. It reads through a `DiscReader`: `DriveReader` for a drive, or another reader, for example an emulated disc in tests.

For each batch of sectors (`batch_sectors`, 16 by default):

1. Read the batch. When the read fails, read the sectors one at a time.
2. Read the sectors again, until `min_reads` reads of each sector (2 by default) give the same bytes. Before each repeated read, read one sector at least 2000 sectors away, so that the drive reads from the disc and not from its cache (`defeat_cache`).
3. When the reader gives C2 error pointers (`use_c2`), a read with a C2 error does not count. Without C2, two equal wrong reads can pass.
4. After `max_reads` reads (16 by default), use the result that most reads gave, and add the sector to `suspicious`. A sector with no good read is silence.

The read offset correction (`read_offset`) is in samples, with the sign of the AccurateRip drive offset list. The rip of a track starts at its first sector plus the offset. Audio before LBA 0 or after the audio lead-out is silence: core does not read the lead-in or the lead-out ("overread").

A track includes the pregap of the next track ("gaps appended"). `TrackRip` gives the CRC-32, the CRC-32 without zero samples, the AccurateRip v1 and v2 checksums, the peak level, the extra reads and the suspicious sectors. Compare the checksums with the AccurateRip database with `match_accuraterip()`.

## Read offset detection

The read offset correction of a drive (`RipOptions::read_offset`) must be correct before a rip can be accurate. `dc_cd` gives two methods. Use the first, and check it with the second.

**The drive offset list.** AccurateRip keeps a list of drives and their offsets at `drive_offsets_url()` (`DriveOffsets.bin`). Get it with a GET request and keep it for some days. `parse_drive_offsets()` reads it: records of 69 bytes, each with the offset (16-bit little-endian), the drive name (33 bytes, padded with 0) and 34 other bytes. `accuraterip_drive_name()` makes the name of the drive from its INQUIRY data: the vendor, padded with spaces to 8 characters, then ` - ` and the product. `find_drive_offset()` finds the name in the list and ignores the case of the letters.

**Key discs.** A key disc is a disc in the AccurateRip database. The database keeps the checksum of frame 450 of each track: the sum of (i + 1) times sample i of the sector 450 sectors after the start of the track, for i from 0 to 587 (32-bit, with wrap). `frame_checksum()` calculates it.

1. Read the TOC, then get the database file of the disc (`AccurateRipId::url()`), and read it with `parse_accuraterip()`.
2. `detect_read_offset()` reads the sectors from 450 - m to 451 + m of each track that is long enough, with no offset correction. m is `offset_margin_sectors(range)`: 6 sectors for the default range of 3000 samples, and at most 10 sectors (5880 samples). Give it a `DiscReader` that does not correct the offset (`DriveReader`).
3. `find_read_offsets()` calculates the checksum of the raw frame at each shift from -range to range. When the frame moves by one sample, the checksum changes by -(the sum of the frame) + 588 times the new sample, so each shift costs a few operations. Each shift whose checksum is the frame 450 checksum of an entry is a vote: the tracks that match and the sum of their confidence. A drive that needs the correction R gives the correct audio at the raw position j + R, so the vote of the main pressing is at R.
4. A different pressing of the disc gives a second vote at R plus the shift of the pressing. Thus use more than one disc. `OffsetFinder` adds the votes of each disc. Its decision is found when the best offset matches at least 3 tracks on at least 2 discs, and no other offset has as many tracks.

The search reads 13 sectors for each track and takes about 0.4 ms for 12 tracks in a Release build (`BM_FindReadOffsets`). `dc_cd` sends no request: the program gets the files with its HTTP client.

## Sector angles (DPM)

`measure_dpm()` finds the angle of the sectors of a CD, DVD or BD with timed reads (data position measurement). The drive must turn the disc at a constant angular velocity: `Drive::set_speed(kbps, Rotation::cav)` asks for it. The result has the layout of the DPM block of an Alcohol 120% MDS file: a start sector, a resolution and one angle in 1/256 turns for each entry. `DiscImage::dpm()` of `dc_fs` keeps it, `write_alcohol()` writes it into the MDS file, and other images keep it in a `.dpm` file next to the image. The method, the precision and the time are in [cd-dpm.md](cd-dpm.md).

## Rip log

`format_rip_log()` writes a plain text log: the program, the drive, the settings, the TOC, the AccurateRip disc identity, the result of each track and a summary. The format is DeckCast's own. It does not copy the log format of another ripper.

## TOC

`parse_toc()` reads READ TOC format 0. This format has no session numbers. When the last track is a data track after audio tracks, it is the second session of an enhanced CD (CD-Extra). The audio then ends 11400 sectors before the data track. When the first track is a data track, the disc is a mixed-mode disc with one session.

`parse_full_toc()` reads READ TOC format 2. It gives the session of each track and the lead-out of each session (point A2h). Use it when the drive supports it, because it does not need the 11400-sector rule.

`Toc::audio_leadout()` gives the end of the audio. The AccurateRip disc ID uses it.

`parse_full_toc()` also reads the disc type from point A0h of session 1 (the PSEC byte) into `Toc::disc_type`: `cd_da_or_rom` (00h), `cd_i` (10h) or `cd_rom_xa` (20h). `parse_toc()` cannot read it, so it sets `unknown`. A CD-i disc has its data in mode 2 sectors. Rip it as a disc image with `Drive::read_raw()`, because the audio rip reads CD-DA only.

## CD+G

A CD+G disc keeps graphics in the R-W sub-channel: six bits (R to W) of each of the 96 sub-channel bytes of a sector. One sector holds 4 packs of 24 symbols. A pack is a graphics pack when its command symbol has the mode 1 and item 1 (value 9). Symbols 2 and 3 are the Q parity of symbols 0 to 3. Symbols 20 to 23 are the P parity of the full pack. The parity is a Reed-Solomon code over GF(64) with the polynomial x^6+x+1. The functions for one pack are in `dc_formats`. See [formats.md](formats.md#cdg-packs).

On the disc, the packs are interleaved. Symbol n of a pack is sent n mod 8 packs later, and symbols 1 and 18, 2 and 5, and 3 and 23 change position. Drives give the data in different forms: raw (interleaved) or de-interleaved, and with one 6-bit symbol in each byte or as 8 channels of 12 bytes (the form of a `.sub` file). `RwLayout` names the six forms that `dc_cd` knows.

- `detect_rw_layout()` decodes some sectors in each form and counts the graphics packs with good parity. It gives the form with the most packs. When it finds fewer packs than `min_cdg_packs`, the disc has no CD+G.
- `decode_rw()` gives the packs of a range of sectors. `RwDecoder` does the same work sector by sector, for a rip that streams. `finish()` gives the packs that are still in the interleave delay.
- `encode_rw()` does the opposite of `decode_rw()`. `cdg_add_parity()` sets the Q and P parity of a pack. The tests use them to make test discs.
- `channels_to_symbols()` and `symbols_to_channels()` change between the channel form and one symbol in each byte.

A `.cdg` file is the packs of the program area, 24 bytes each, with one 6-bit symbol in each byte. A player of MP3+G or FLAC+G files reads the file with the same name as the audio file.

## CD+EG and CD+MIDI

Symbol 0 of a pack gives the mode and the item. Value 9 (mode 1, item 1) is CD+G. Value 10 (0Ah, mode 1, item 2) is the second half of CD+EG (extended TV graphics). Value 24 (18h, mode 3, item 0) is CD+MIDI. The parity and the interleave are the same as for CD+G, so `decode_rw()` and `detect_rw_layout()` also work for these discs. A CD+G player uses only the packs with value 9 and ignores the others.

- `scan_subcode()` checks the parity of each pack and counts the good packs for each value of symbol 0. It gives the indices of the bad packs. A kind of data counts only when it has `min_packs` good packs (default 4). A track with 0Ah packs is CD+EG. A track with 9 packs and no 0Ah packs is CD+G. A track with 18h packs is CD+MIDI. A track can have graphics and MIDI. `subcode_kind()` gives the name, for example "CD+EG and CD+MIDI".
- `CdgScreen` decodes CD+G and CD+EG graphics. It has two memories of 300 x 216 pixels, a 16-colour table for each memory, and a 256-colour table. It starts as a CD+G player: it shows and changes the primary memory. A CD+EG memory control pack sets the display memory (DM) and the working memory (WM).
  - DM 0 is the 1-plane state: each pixel code has 8 bits, the secondary memory gives the upper 4 bits, and the 256-colour table gives the colour. The loads of the 256-colour table take effect at the next memory control pack. In this state, the item 1 instructions work only with WM 3, and the presets set the secondary memory to 0.
  - DM 1, 2 and 3 are the 2-plane state: two 16-colour pictures. DM 1 shows the primary memory, DM 2 the secondary memory, and DM 3 the sum of the two colours (15 at most). The item 1 instructions change the memories that WM selects. Only the item 2 Load CLUT 16 and 17 work in this state.
  - `render()` gives 8-bit RGB of the full memory, with the border outside the font rows 1 to 16 and the font columns 1 to 48.
- `extract_midi()` gives the MIDI bytes of the good CD+MIDI packs, with the pack of each byte. The time of a byte is its pack divided by 300. Symbol 1 of a MIDI pack is the number of bytes (0 to 12). Symbols 4 to 19 are one stream of 96 bits, 3 bytes in each 4 symbols.
- `midi_to_smf()` makes a Standard MIDI File (format 0) with one tick for each pack: 300 ticks for each quarter note at 1 000 000 µs for each quarter note. It parses the stream with the MIDI 1.0 rules: running status, SysEx in more than one pack, and real-time bytes in other messages. The file keeps the channel messages and SysEx. The time of an event is the pack of its last byte. The End of Track event is at the end of the track.
- `pack_midi()` puts timed MIDI bytes into packs: at most 12 bytes in a pack, and at most 110 bytes (default) in any 12 consecutive packs. A byte goes into its pack or a later one. `midi_window_peak()` gives the most bytes in any 12 consecutive packs; the limit of IEC 60908 is 125.

The code follows the clean-room description `dub/clean-room/cd-subcode-modes.md` (IEC 60908, clauses 23 and 24). The description lists the points that the standard does not settle. `CdgScreen` uses these choices: the start state is DM 1 and WM 1; in the 1-plane state, the item 1 Load CLUT instructions set the upper 4 bits of the 256-colour entries 0 to 15; and each memory has its own scroll offsets.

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

## CTDB checksums

The CUETools database (CTDB) keeps checksums of rips that users sent. `dc_cd` makes the lookup URL and reads the answer. It sends no request: the program sends the GET request with its HTTP client. HTTP 404 means that the database does not have the disc.

- `ctdb_toc()` gives the TOC as CTDB writes it: the LBA of each track, with `-` before a data track, then the lead-out, with `:` between the values. For example `0:15213:32164:46442`.
- `parse_ctdb_response()` reads the XML answer: an `entry` element for each pressing, with the attributes `id`, `crc32`, `confidence`, `toc`, `trackcrcs`, `hasparity` (the address of the repair data), `npar`, `stride` and `syndrome`. An old answer can have `parity` in place of `syndrome`. Then `dc_cd` calculates the syndromes from the parity.
- `CtdbAccumulator` calculates the checksum of each audio track during a rip. Give it the audio of all audio tracks of the first session in order. It keeps only the checksums and 11760 samples at the edges of each track.
- `CtdbAccumulator::match()` compares the checksums with the entries.

The checksum of a track is the CRC-32 (the zlib form) of its audio bytes. The first 5880 samples (10 sectors) of the disc are not in the checksum of the first track. The last 5880 + r samples are not in the checksum of the last track, where r is the audio length in samples modulo 5880.

A pressing can have its audio at a different offset. Thus `match()` also calculates the checksum of each track with the audio shifted by -5880 to 5880 samples. A sliding CRC makes each shift cost a few operations: when the window moves by one byte, the first byte goes out with a table of x^(8L) mod P, and the next byte comes in. `match()` uses shift 0 when an entry matches there. Otherwise it uses the shift with the most confidence.

`CtdbAccumulator::disc_crc()` gives the checksum of the whole disc (the `crc32` of an entry) at a shift. Its range is the range of the track checksums from the first track to the last track.

## CTDB repair

CTDB keeps repair data for most entries. With it, `dc_cd` can find the offset of the pressing from one entry and correct a rip that has errors. Make the accumulator with `CtdbAccumulator(toc, true)`: then it also calculates the syndromes during the rip. This adds about 0.5 MB of memory. In a Release build it adds about 60 ms for each minute of audio (`BM_CtdbSyndromesMinute`).

The format:

- The words are the 16-bit little-endian values of the audio, from the start of the first audio track. A row is 11760 words (5880 samples). Row 0 and the words after row K are not in the code, where K is the number of words divided by 11760, minus 2. Thus each column y has K data words: the words (k + 1) * 11760 + y, for k from 0 to K - 1.
- Each column is a Reed-Solomon code over GF(2^16), with the field polynomial x^16 + x^12 + x^3 + x + 1 (0x1100B) and the primitive element x (a). The code has the roots a^0 to a^(n-1).
- The syndrome S_i of a column is the value of the data polynomial at a^i: S_i = d_0 a^(i(K-1)) + d_1 a^(i(K-2)) + ... + d_(K-1).
- The repair data at `hasparity` is n rows of 11760 syndromes (16-bit little-endian): first S_0 of each column, then S_1 of each column, and so on. The lookup answer gives the first n syndromes of column 0 in `syndrome` (Base64).
- The old `parity` attribute is the 8 parity words of column 0: the remainder of d(x) x^8 divided by the generator (x + a^0)...(x + a^7), highest coefficient first. Then S_i is the sum of p_k a^(-i(k+1)).

The steps:

1. `check()` compares column 0 of the rip with the `syndrome` of an entry at each shift from -5879 to 5879 samples. At each shift, the difference of the syndromes gives the error locator (Berlekamp-Massey). `check()` takes the shift with the fewest errors, and shift 0 or the smallest shift first. It then compares the checksum of the disc at that shift. `has_errors` is false when the column has no errors and the checksum is the same.
2. When `has_errors` is true and the entry has `hasparity`, get the first rows of the repair data with a GET request and a `Range` header: bytes 0 to `ctdb_parity_bytes(n)` - 1. CUETools gets 4 rows first, then 8 and 16 when they are necessary.
3. `repair()` subtracts the syndromes of the rip from the repair data in each column. Then it finds the locator (Berlekamp-Massey), the error positions (Chien search) and the error values (Forney). Each column can have up to n/2 wrong words. `can_recover` is false when a column has more. `repair()` fails with `conflict` when the first column of the data is not the `syndrome` of the entry.
4. `crc_ok` tells if the rip with the fixes has the checksum of the entry. `repair()` calculates it from the fixes, because the CRC is linear: it needs no second pass over the audio.
5. `CtdbRepair::apply()` adds the fixes to the audio. Give it the audio in parts in any order, each with its first byte. `sectors()` gives the changed sectors for the rip log.

The shift of a repair moves the columns: column y at shift s is the words (k + 1) * 11760 + y + 2s of the rip. When y + 2s is outside the row, it is the next or the previous column with one word taken out at one end and one word put in at the other end. The accumulator keeps the first two rows and the words after row K - 1 for this.

`dc_cd` sends no request. The program gets the repair data with its HTTP client.

## CTDB submission

`CtdbAccumulator::submission()` makes the form of a submission to `ctdb_submit_url()`, as the CUETools client sends it:

- `parity`: the 8 parity words of column 0 (Base64). `syndrome`: the first `npar` syndromes of column 0 (Base64).
- `confirmid` when the rip confirms an entry. Then the syndromes and the checksums are at the shift of that entry (`CtdbSubmitInfo::shift`, from `check()`).
- `ctdb` (2), `npar`, `maxid` (the largest entry `id` of the lookup), `toc`, `crc32` (the disc checksum as a signed decimal number), `trackcrcs` (8 hexadecimal digits for each track) and `confidence`.
- `userid`, `quality`, and `drivename`, `barcode`, `artist` and `title` when they are not empty.

`ctdb_submit_body()` writes the form as `multipart/form-data`. Send it with a POST request and the header `Content-Type: multipart/form-data; boundary=` and the boundary. `parse_ctdb_submit_response()` reads the answer. When `parity_needed()` is true, make the submission again with `parity_file` true and `npar` from the answer, and send it again. Then the body also has the file `data.bin`: `npar` rows of syndromes, as the repair data. A program that does not keep the accumulator can make the submission once with `npar` 16 and `parity_file` true, and keep it. `ctdb_reduce_submission()` then gives the first send (`parity_file` false) and the send with the rows that CTDB asks for.

Rules for the program:

- Send a rip only when it is good: for example when AccurateRip or CTDB found it accurate, or when the rip had no errors. CUETools sends `quality` 100 for a rip with no failed sectors.
- `userid` identifies the installation. Use a random value that the program keeps, not personal data or a hardware serial number.
- Send a rip only when the user agrees. The submission sends the TOC, the checksums and the metadata to the service.
- A track under 20 sectors has no checksum, so `submission()` fails with `unsupported` for such a disc.

The tests do not send data to CTDB.

## CRCs

`Crc32` is the CRC-32 of zlib. Rip logs give it for the audio of each track ("copy CRC"). `Crc32SkipZero` skips the 16-bit samples that are zero. `crc16_ccitt()` is the CRC of the Q sub-channel and of CD-TEXT packs; the disc stores it inverted. `Md5` is the MD5 digest of RFC 1321, for the checksum files of DDP filesets. Do not use it for security. These three come from `dc_base`.

## Disc writing

`write_disc()` writes an audio CD in one pass (session at once, also known as disc at once). This write type lets core write CD-TEXT, ISRC, the catalogue number, index marks and pregaps of any length.

### Layout

A `DiscLayout` has 1 to 99 `BurnTrack`s, an optional catalogue number (MCN, 13 digits) and optional CD-TEXT.

| `BurnTrack` field | Meaning |
| --- | --- |
| `sectors` | The length from index 1. At least 300 sectors (4 s) |
| `pregap` | The sectors of index 0 before index 1. Must be 0 for track 1 |
| `indexes` | Index 2 and up, in sectors from index 1, in increasing order |
| `isrc` | 12 characters, A-Z and 0-9, or empty |
| `pre_emphasis` | The audio has 50/15 µs pre-emphasis |
| `copy_permitted` | Set the "digital copy permitted" flag |

Track 1 always has the standard 2-second pregap. The writer writes it as silence. The audio is one stream from LBA 0: track 1, then the pregap and the audio of each next track. `layout_sectors()` gives its length.

`validate_layout()` checks the layout and names the problem. `write_disc()` calls it first.

### The write

The `BurnSource` gives the audio stream (16-bit little-endian stereo) in order. `write_disc()` does these steps:

1. It checks that the disc is blank and that the audio fits (READ DISC INFORMATION).
2. It sets the write speed (SET CD SPEED). A drive that refuses keeps its own speed.
3. It reads the Write Parameters mode page (05h), sets session at once, BUFE, test write and the data block type, and sends it back (MODE SENSE and MODE SELECT).
4. It sends the cue sheet (SEND CUE SHEET).
5. With CD-TEXT, it writes the R-W sub-channel of the lead-in from the lead-in start (a negative LBA): 96 bytes for each sector, 4 packs in each sector.
6. It writes the 150 sectors of the pregap of track 1 as silence, from LBA -150.
7. It writes the audio stream from LBA 0, 26 sectors in each WRITE command.
8. It sends SYNCHRONIZE CACHE. The drive then writes the lead-out and closes the disc. The writer waits until TEST UNIT READY gives GOOD.

When the drive reports "not ready" with ASC 04h (for example "long write in progress", because its buffer is full), the writer waits `poll_interval` and sends the command again, for up to `busy_timeout`.

After a failure or a cancel, the writer still sends SYNCHRONIZE CACHE, so that the drive stops the write. A CD-R that was not written fully cannot be used.

`test_write` makes the drive do all the steps with the laser at read power. Use it to test a drive and a layout without a disc to lose.

### Write offset

`write_offset` moves the audio on the disc by a number of samples (at most 5880). A positive value moves it later: the writer sends silence first and does not write the last samples of the stream. A negative value moves it earlier: the writer does not write the first samples and adds silence at the end. The source gives the whole stream in each case. To correct the write offset of a drive, give the negative of the offset that a read-back test measured.

### Cue sheet

`make_cue_sheet()` makes the entries of SEND CUE SHEET. Each entry has 8 bytes: CTL/ADR, track number, index, data form, SCMS, and the absolute time as binary minutes, seconds and frames (LBA 0 is 00:02:00).

| Entry | Contents |
| --- | --- |
| Lead-in | Track 0, index 0. Data form 01h (the drive makes the data), or 41h with CD-TEXT (the program also sends the R-W sub-channel) and the lead-in start time |
| Catalogue number | Two entries with ADR 2: the 13 digits as ASCII, and a 0 at the end |
| ISRC | Two entries with ADR 3 before the track: the track number and 6 characters as ASCII in each |
| Index 0, 1, 2 and up | ADR 1, data form 00h (the program sends 2352 bytes for each sector) |
| Lead-out | Track AAh, index 1, data form 01h |

The track number and the index are binary. Pre-emphasis sets CTL bit 0 (10h in the byte), and "copy permitted" sets CTL bit 1 (20h).

### CD-TEXT for writing

`encode_cd_text()` makes the 18-byte packs of a `CdText`: the text packs of each block (80h to 85h, 8Eh, 86h and 87h), then the 3 size information packs (8Fh). The sequence numbers run over all blocks. UTF-8 text becomes ISO 8859-1. A character that ISO 8859-1 does not have becomes `?`. The limit is 256 packs.

`cd_text_lead_in()` puts 4 packs in each 96-byte sector, as 6-bit symbols in bits 5 to 0 of each byte. The packs repeat, so that the last sector is followed by the first without a break.

### R-W subcode in the program area

The drive always makes the P and Q sub-channels from the cue sheet: the track and index marks, the times, the ISRC, the catalogue number and the flags. The R to W sub-channels of the program area can hold other data, for example CD+G graphics (karaoke).

To write R-W data, set `DiscLayout::rw_subcode` and call the `write_disc()` overload with a subcode source. The subcode source gives 96 bytes for each sector from LBA 0, in the same order as the audio. The data is in the packed R-W format of a `.cdg` file: four 24-byte packs in each sector, with the data in bits 5 to 0 of each byte. The drive interleaves the data and adds the error correction.

With R-W data:

- The track entries of the cue sheet have data form 40h (2352 bytes of audio, then 96 bytes of packed R-W data).
- The Write Parameters page has data block type 3.
- Each sector that the writer sends has 2448 bytes. The pregap of track 1 has silence and no R-W data.
- The write offset moves the audio only. The R-W data stays aligned to the sectors.

### Track at once

`write_disc_tao()` writes each track in a separate pass (track at once). Some drives and discs do not support session at once; use track at once for them. Track at once cannot write CD-TEXT, R-W subcode or index 2 and higher, because the drive makes the lead-in and the Q sub-channel itself. `validate_tao_layout()` checks this. The pregap of each track after track 1 must be 150 sectors, because the drive writes a 2-second pause before each track.

The source gives the same stream as for `write_disc()`. The writer reads the pregap sectors of the stream, but it does not write them: the drive writes silence there. The write offset applies to the whole stream.

For each track, the writer does these steps:

1. It sets the Write Parameters page: write type 1 (track at once), the control bits of the track in the track mode (bit 0 pre-emphasis, bit 1 copy permitted), data block type 0 (2352 bytes of audio), the audio pause length 150 (bytes 14 and 15), the catalogue number (bytes 16 to 31, MCVAL 80h in byte 16) and the ISRC of the track (bytes 32 to 47, TCVAL 80h in byte 32).
2. It reads the next writable address of the invisible track (READ TRACK INFORMATION, address type 01b, track FFh). The NWA_V bit (byte 7, bit 0) must be set.
3. It writes the audio of the track from that address, 26 sectors in each WRITE command.
4. It sends SYNCHRONIZE CACHE and waits until the drive is ready. This ends the track.

At the end, CLOSE TRACK/SESSION with close function 2 closes the session: the drive writes the lead-in and the lead-out.

Most drives put link sectors between two tracks. Thus the tracks on the disc can start some sectors later than `layout_track_starts()` gives. Read the TOC of the written disc for the real positions. For the same reason, `verify_disc()` can find differences after track 1 on a disc that was written track at once.

### Erasing a CD-RW

`Drive::read_disc_information()` gives the disc status (empty, incomplete or complete), the state of the last session, whether the disc is erasable, the number of sessions, the first track, the first and last track of the last session, the lead-in start and the capacity.

`blank_disc()` erases a CD-RW with BLANK (`BlankType::minimal` takes about a minute, `BlankType::full` takes as long as a full write). It waits until the drive is ready. A disc that is not erasable gives `unsupported`.

### Disc images

`write_image_disc()` writes a disc image to a blank CD-R or CD-RW. The image can have audio, Mode 1 and Mode 2 tracks in one or more sessions. The source gives raw 2352-byte sectors. The writer uses session at once (SAO) for each session:

1. It sets the Write Parameters page: write type 2, data block type 0 (raw), the session format of the session (00h, 10h CD-i or 20h CD-ROM XA), and multi-session 11b for each session except the last one (with `keep_open`, for the last one too).
2. For a session after the first one, it reads the next writable address of the invisible track (READ TRACK INFORMATION). This address must be index 1 of the first track of the session, because the data of the image points to its own sectors. Another address stops the write with `conflict`. A drive gives 11400 sectors after the first session and 6900 sectors after the others.
3. It sends the cue sheet of the session (`make_session_cue_sheet()`).
4. It writes the sectors from 150 sectors before index 1 of the first track. The sectors that the image does not hold (the 2-second pregap) are zeros.
5. It sends SYNCHRONIZE CACHE. The drive writes the lead-in and the lead-out and closes the session.

| Sector form | Data form | The drive makes |
| --- | --- | --- |
| `audio` | 00h | Nothing |
| `mode1` | 11h | The sync, the header and the EDC/ECC |
| `mode2_xa` | 21h | The sync, the header and the EDC/ECC of each form; the subheader comes from the image |
| `mode2_formless` | 31h | The sync and the header |

The lead-in and the lead-out entries have the form in which the drive makes all data (01h, 14h, 24h or 34h), with the control bits of the first and of the last track. The catalogue number is in the first session only. The writer does not write CD-TEXT, R-W sub-channel data or a write offset. Use `write_disc()` for an audio disc with these.

### Data discs

`write_data_disc()` writes 2048-byte sectors (for example an ISO 9660 or UDF image) as one track in a new session. `Drive::current_profile()` (GET CONFIGURATION) gives the media, and `write_model()` gives the steps for it. `profile_name()` gives the name of the media for a log, and `media_family()` gives CD, DVD or BD.

| Write model | Media | Steps |
| --- | --- | --- |
| `cd_track_at_once` | CD-R, CD-RW | Write Parameters page: TAO, track mode 4, data block type 8 (Mode 1), Multi-session 11b with `keep_appendable`. WRITE at the next writable address of the invisible track, SYNCHRONIZE CACHE, CLOSE SESSION (010b) |
| `sequential_dvd` | DVD-R, DVD-RW sequential, DVD-R DL | DAO: Write Parameters page (write type 2, track mode 5), RESERVE TRACK, WRITE, SYNCHRONIZE CACHE. No close. Incremental (also the automatic choice with `keep_appendable`): write type 0 with fixed packets of 16 sectors (LS_V, link size 16, FP), WRITE, SYNCHRONIZE CACHE, CLOSE TRACK (001b) and CLOSE SESSION (010b) |
| `sequential_plus` | DVD+R, DVD+R DL, BD-R (SRM) | No Write Parameters page. WRITE at the next writable address of the last track, SYNCHRONIZE CACHE, CLOSE TRACK (001b), then CLOSE SESSION (010b) with `keep_appendable`, or a finalization: 101b for DVD+R, 110b for BD-R |
| `overwrite` | DVD-RAM, DVD+RW, DVD-RW restricted overwrite, BD-RE | No Write Parameters page. WRITE from LBA 0 and SYNCHRONIZE CACHE. A new DVD+RW (BG format 0 in READ DISC INFORMATION) first gets FORMAT UNIT with format type 26h and 0xFFFFFFFF blocks, and after the data CLOSE SESSION (010b) stops the background format. A BD-RE that is not formatted is refused |

The data is padded with zeros to 300 sectors on a CD (the smallest track) and to whole 32 KiB blocks (16 sectors) on a DVD or BD. Each WRITE has 16 sectors. `DataBurnReport` gives the profile, the model, the write type, the first LBA, the sectors with the padding, and if the disc stays appendable. A test write is possible on CD and DVD-R only. `Drive::read_data()` reads 2048-byte sectors back with READ (10), for a verification of the written disc.

#### Dual-layer DVDs

A DVD-R DL or DVD+R DL has two layers. The layer break is the number of sectors on layer 0. The data continues on layer 1 after it. With `layer_break` at 0, the drive keeps its own value: most drives fill layer 0 first. Set `DataBurnOptions::layer_break` to choose the break. The writer then does these steps before the first WRITE:

1. It checks the media: only DVD-R DL and DVD+R DL (`takes_layer_break()`) take a layer break, and the disc must be blank.
2. It checks the value: a multiple of 16 sectors, and no more data on layer 1 than on layer 0.
3. It reads the L0 capacity with READ DISC STRUCTURE format 20h (`Drive::read_layer_boundary()`). The break must not be after it.
4. It sends the break with SEND DISC STRUCTURE format 20h (`Drive::set_layer_break()`): a parameter list of 12 bytes with the L0 capacity in bytes 8 to 11.

`DataBurnReport::layer_break` gives the break that was set, or 0. `balanced_layer_break()` gives a break that puts half of the data on each layer, in whole blocks of 16 sectors, and not more than the largest layer 0 of a DVD+R DL (`dvd_plus_r_dl_layer0`, 2,086,912 sectors). Data that fits on layer 0 gives 0.

`Drive::read_physical_format()` reads READ DISC STRUCTURE format 00h of a DVD: the book type, the number of layers, the track path (OTP or PTP) and the physical sector numbers of the data area. `PhysicalFormat::layer0_sectors()` gives the layer break of a dual-layer OTP disc, for the layer-break file of a disc image.

### Drive tools

`drive_tools.hpp` has the commands that a user sends to a drive outside of a read or a write.

| Function | Command | Effect |
| --- | --- | --- |
| `rezero()` | REZERO UNIT (01h) | The drive seeks to the start of the disc |
| `lock_tray()` | PREVENT ALLOW MEDIUM REMOVAL (1Eh) | Locks or unlocks the tray: a locked tray does not open with the eject button |
| `synchronize_cache()` | SYNCHRONIZE CACHE (35h) | Writes the cache of the drive to the disc and waits until the drive is ready |
| `close_disc()` | CLOSE TRACK/SESSION (5Bh), IMMED | Closes a track, the session or the disc. For the disc, the current profile gives the close function: 101b on DVD+R and DVD+R DL, 110b on BD-R, else 010b |
| `read_profiles()` | GET CONFIGURATION (46h), RT 00b, feature 0000h | Each profile that the drive knows, and the current profile |
| `read_capabilities()` | MODE SENSE (10), page 2Ah | The media that the drive reads and writes, the CD-DA features (C2 pointers, R-W data, ISRC, catalogue number), the tray and its lock, the buffer size and the write speeds |
| `read_region()` | REPORT KEY (A4h), key format 08h | The region of a DVD drive (RPC Phase II), the type, and the changes that the user and the vendor have left |
| `set_region()` | SEND KEY (A3h), key format 06h | Sets the region from 1 to 8. Each change uses one of the few changes of the drive. After the last change, the region cannot change again. Ask the user before this command |
| `read_format_capacities()` | READ FORMAT CAPACITIES (23h) | The current capacity and the formats that FORMAT UNIT can use |
| `format_bd_re()` | FORMAT UNIT (04h), IMMED | Formats a BD-RE with spare areas (type 30h) or without (type 31h). The blocks come from READ FORMAT CAPACITIES. A formatted disc gets subtype 00b (quick reformat), a new disc 11b (quick certification) |

The tests (`libs/cd/tests/drive_tools_test.cpp`) send each command to the emulated writer: the tray lock and its state in page 2Ah, the cache with a busy drive, the profile list with the current profile, each capability bit and the write speeds, the close functions of CD-R, DVD+R, DVD+R DL and BD-R, the region (read, change, a bad region, no changes left, a drive without regions), and the format of a new and a formatted BD-RE with and without spare areas.

### PQ sheet

A replication plant checks a master against its PQ sheet. `format_pq_sheet()` writes it as text, and `format_pq_csv()` writes it as CSV. Both give one row for each index of each track, and a row for the lead-out (track AA).

| Column | Contents |
| --- | --- |
| Track, Index | The track number and the index number |
| Start | The absolute disc time, MM:SS:FF. Track 1 index 1 is at 00:02:00 |
| Length | For index 1: the length of the track from index 1 to the next track |
| ISRC | The ISRC, or "-" |
| Emphasis, Copy | The pre-emphasis flag and the copy flag |

The text form has a header with the title and the performer (from the first CD-TEXT block), the catalogue number, the track count, the total time, the lead-out time, and if the disc has CD-TEXT and R-W subcode. The CSV form also gives the start as an LBA.

### Read-back verification

`verify_disc()` reads a written disc again and compares it with the audio stream that was written. Give it a `DiscReader` (for example `DriveReader`), the `DiscLayout` and a `BurnSource` that gives the same stream as the write.

1. The shift search. The source is read up to the first sample that is not zero, and the next `probe_samples` samples (1 s) are kept. The disc is read around that position. The shifts from 0 to `max_shift` samples are tried in order of size (0, 1, -1, 2, -2 ...). The first shift that makes the disc the same as the probe is the result. A shift that is not 0 tells that the write offset and the read offset together are not correct.
2. The comparison. The disc is read from LBA 0 to the lead-out with the read offset correction (`read_offset`, as in `RipOptions`). Each sector is compared with the source, after the shift is removed. A sector that is not the same is read again with the cache defeated, at most `max_reads` reads in total. The read that has the fewest different samples is kept.
3. The report. `VerifyReport` gives the shift, `shift_found`, the number of repeated reads, and for each track the CRC-32 of the source and of the disc, the number of different samples and the different sectors (LBA). A track starts at its index 1 and ends at the index 1 of the next track, so the pregap of a track is in the track before it.

Samples that the shift moves before LBA 0 or after the lead-out are not compared. The verification keeps at most about 1 s of the source in memory, so the source is read only once.

### Status

The writer is tested against an emulated writer only. It has not written a real disc yet. Test it with `test_write` on real drives before release. Disc copy is tested against an emulated source drive and an emulated writer only. Track at once is tested against the emulated writer only. R-W subcode is tested against the emulated writer only; test CD+G on real drives, because some drives do not support data form 40h. Data discs are tested against the emulated writer only; test each media type on real drives before release. The speed of DVD and BD writes is the speed of the drive: `write_kbps` goes to SET CD SPEED, which most DVD and BD drives use for CDs only.

## Disc copy

A copy has three steps. `copy_disc()` does all of them for a source drive and a target drive. For a copy with one drive, call the steps one by one and change the disc between them.

1. `scan_layout()` makes the `DiscLayout` of the audio from the TOC and the Q sub-channel (`drive_q_source()` reads it with READ CD):
   - The pregap of each track after track 1: a binary search for the first sector before index 1 whose Q position has the number of the track, at most `max_pregap` sectors (60 s) before index 1.
   - The ISRC of each track and the catalogue number: the first valid ADR 3 and ADR 2 entries in the first `code_sectors` sectors (4 s) of the track. A catalogue number of 13 zeros is ignored.
   - With `find_indexes`, index 2 and higher: one sector in each `index_step` sectors (1 s), then a binary search for each change of index.
   - The pre-emphasis and copy flags from the TOC.
   Q data that is not a valid position (another ADR, a bad CRC) is skipped, and the next sector is read, at most `q_tries` sectors. Thus a pregap or index can be a few sectors wrong when the Q data near it is bad.
2. `rip_disc()` rips the audio stream from LBA 0 to the end of the audio with `rip_track()` for each track: the stream that `write_disc()` needs. The read offset is corrected. `DiscRip::ok()` tells if each sector had `min_reads` equal reads.
3. `write_disc()` writes the layout and the stream. `copy_disc()` keeps the stream in an image file (raw 16-bit little-endian stereo) between the rip and the write, and it does not delete the file. To check the copy, read it back with `verify_disc()` and a source that reads the image file.

`copy_disc()` also copies the CD-TEXT, when the source has CD-TEXT that fits the layout. It copies the audio of the first session only: a data track (for example of an enhanced CD) is not copied. A disc with audio before track 1 (a hidden track) or with a data track 1 gives `unsupported`.

## DDP filesets

A DDP fileset is the master that a CD replication plant reads. `dc_cd` writes and reads the audio CD form of DDP 2.00, as the open specification `docs/specs/ddp.md` describes it. The DDP functions use the same `DiscLayout` and `BurnSource` as disc writing. Thus a program can write a layout to a disc or to a fileset with the same data, and burn a reference CD from a fileset.

### Write

`write_ddp()` writes these files into a directory:

| File | Contents |
| --- | --- |
| `DDPID` | Level `DDP 2.00`, the UPC/EAN, the master identifier and type `CD` |
| `DDPMS` | One map packet for the main data, one for the PQ file and one for the CD-TEXT file |
| `PQDESCR` | The lead-in packet with the UPC/EAN, each index of each track, and one lead-out packet |
| `IMAGE.DAT` | 150 sectors of silence (the pregap of track 1), then the audio stream of the layout |
| `CDTEXT.BIN` | The CD-TEXT packs of `encode_cd_text()`, when the layout has CD-TEXT |
| `CHECKSUM.MD5`, `CHECKSUM.TXT` | The MD5 and the CRC-32 of each other file, when `DdpWriteOptions::checksums` is true |

The PQ file has the ISRC of a track in the first packet of the track, and the UPC/EAN in the lead-in packet. The control flags are `01` (no flags), `11` (pre-emphasis), `21` (digital copy permitted) or `31`. The map packet of the main data has SSM `7`, SCR `1` and PRE2 `150`. `make_ddp_id()` and `make_ddp_pq()` give the records without a file.

### Read

`read_ddp()` opens `DDPID` and `DDPMS`, finds the other files from the map stream and accepts file names in any case. `parse_ddp_pq()` reads the PQ file into a `DiscLayout` and checks the rules of the specification. It accepts the variants of other writers: two lead-out packets, lead-out `A2`, the TOC points `A0` and `A1`, an ISRC in each packet of a track, and index 0 and index 1 at the same time. A data track or four-channel audio gives `unsupported`. `DdpImage::warnings` holds the problems that do not stop the read, for example a UPC/EAN that is only in `DDPID`, SCMS, a track shorter than 4 s or a CD-TEXT pack with a bad CRC. The readers keep an ISRC or a UPC/EAN that breaks a rule of `validate_layout()`, and add the message of the check to the warnings. Thus a layout with no warnings is always valid. A file name from the map stream or a checksum file must be 1 to 255 printable ASCII characters with no path separator; the readers do not open another name, so a damaged fileset cannot name a file outside its directory.

`DdpImage::first_pregap` is the time of index 1 of track 1 in the main data. `ddp_audio_source()` gives the audio from that point, the stream that `write_disc()` needs. Audio in a pregap of track 1 that is longer than 2 s is not in the `DiscLayout`.

### Checksums

`verify_ddp_checksums()` checks each file with the extension `.md5` and each small text file that starts with `[CRC32 Checksum]`. It reads the MD5 forms `hash  name`, `hash *name` and `hash -name`, and a file with only one MD5 (the MD5 of the main data). A missing file gives a `DdpChecksum` with an empty `actual`.

## Sources

The implementation follows public documents. No code was copied.

- MMC and SPC command sets: the public drafts of T10 (MMC-3, MMC-6 and SPC-3).
- Q sub-channel and CD-TEXT layout: the public descriptions of the Red Book data (IEC 60908) in the MMC drafts, and the CD-TEXT annex of MMC-3.
- AccurateRip checksums, disc IDs, URL and file format: the AccurateRip page of the Hydrogenaudio wiki (https://wiki.hydrogenaudio.org/index.php?title=AccurateRip) and the public source code of whipper and ARver, read for the algorithm only.
- freedb disc ID: the CDDB disc ID description of freedb.
- Data discs: the "libburn cookbook" (`doc/cookbook.txt` of libburn, a description of the MMC steps for each media type by Thomas Schmitt), for the write types, the Write Parameters fields, RESERVE TRACK, the close functions of each media and the DVD+RW background format. The profile numbers are from the MMC-6 draft of T10.
- Track at once: the layout of the READ TRACK INFORMATION data (`struct track_information`) in the Linux header `include/uapi/linux/cdrom.h`, the Write Parameters page (`write_param_page`) in the Linux header `include/linux/cdrom.h` (tag v6.4), and the CLOSE TRACK/SESSION command, the MCN and ISRC fields and the audio pause length in the public source code of libburn (`libburn/mmc.c`), read for the formats only.
- CD+G packs, interleave and parity: the CD+G description of Wikipedia (https://en.wikipedia.org/wiki/CD%2BG), "CD+G Revealed" by Jim Bumgardner (jbum.com), and the public source code of the CD+G reader of FatzAudio (`disc_cdg.c`), read for the algorithm only. These sources do not agree on the order of the symbol swap and the delay, or on the form of the raw data of a drive. For this reason `detect_rw_layout()` tries all forms and accepts both orders of the parity weights.
- CD+EG and CD+MIDI: the clean-room description `dub/clean-room/cd-subcode-modes.md` of the DeckCast project files and its test vectors. That description is from IEC 60908:1999 (clauses 23 and 24, and Annex F) and lists the other sources it checked. The code was written from the description only, without the source code of other readers.
- Read offsets: the frame 450 checksum and the format of the drive offset list (`DriveOffsets.bin`) were found in the public source code of CUETools, read for the method only. The key disc method is the method of other rippers: read a disc of the database with no correction and find the shift.
- CTDB: the lookup, the answer format and the checksum were found in the public source code of CUETools (https://github.com/gchudov/cuetools.net, GPL 2.0 or later) and of Rip Rip Hooray! and cdtoc by Blobfolio (WTFPL), read for the method only, and checked against the live lookup service. The repair data format and the submission form were found in the same CUETools source, also for the method only. The Reed-Solomon decode (Berlekamp-Massey, Chien search and Forney) is the textbook method. The tests check the format against the expected values of the CUETools tests: the syndromes at shifts of 0, 48 and -48 samples, the parity and the checksum of noise from the .NET random generator. The sliding CRC uses the polynomial arithmetic of the CRC-32 combine method (x^(8n) mod P).
- Game discs: the Kreon commands and the security sector are from the pages "Xbox Game Disc" and "DVD Drive" of the xboxdevwiki (https://xboxdevwiki.net) and from the public source code of redumper (`scsi/cmd.ixx`, `dvd/xbox.ixx`, GPL 3.0) and xbox-tools (`ss-parser/main.c`), read for the facts only. The cache command of the LG drives, the frame layout, the EDC and the disc sizes are from the public source code of friidump (`hitachi.c`, `unscrambler.c`, `disc.c`, `dvd_drive.c`, `ecma-267.c`, GPL 2.0 or later), read for the facts only, and from the page "Wii disc" of wiibrew.org. The calculation of the scramble value is new.
- Disc type: the point A0h description of the full TOC in the MMC-3 draft of T10.
- DPM: the layout of the DPM block of an MDS file and the meaning of its entries (1/256 turns from the start sector, linear between entries) were found in the public source code of libmirage (CDEmu, `images/image-mds/parser.c` and `mirage/disc.c`), read for the format only. The rotation control of SET CD SPEED is from the MMC-3 draft of T10. The measure (anchor reads and the unwrap of the turns) is DeckCast's own.
- macOS drive access: the public headers of the IOSCSIArchitectureModelFamily project of Apple (`SCSITaskLib.h`, `SCSITask.h` and `SCSICmds_REQUEST_SENSE_Defs.h`, https://github.com/apple-oss-distributions/IOSCSIArchitectureModelFamily) and the Disk Arbitration reference of Apple.
- DDP filesets: the open specification `docs/specs/ddp.md` of this repository. MD5: RFC 1321.
- Disc writing (cue sheet entries, data forms, the Write Parameters page, the CD-TEXT lead-in and the busy sense codes): the MMC-3 draft of T10. The T10 drafts were not available online during the work, so the byte layouts were checked against the public source code of cdrdao (https://github.com/cdrdao/cdrdao, files `dao/GenericMMC.cc`, `dao/CdTextSubChannelEncoder.cc`, `dao/PWSubChannel96.cc` and `trackdb/Msf.cc`) and the Linux header `include/uapi/linux/cdrom.h`, read for the formats only.

## Tests

The tests make drive responses byte by byte (`libs/cd/tests/cd_test_util.hpp`). They need no drive. On macOS, a test checks the device names of the IOKit transport: a bad name, an unknown registry entry and an unknown disk. The transport itself needs a real drive, so CI does not test it. `libs/cd/tests/emulated_disc.hpp` emulates a disc with sectors that give wrong reads, C2 errors or read failures a set number of times. The drive tests use it behind an emulated SCSI transport. The ripper tests check the offset correction, silence at the edges of the disc, re-reads, C2 errors, suspicious sectors and read failures. The disc ID tests use the six-track example disc of the MusicBrainz documentation. The checksum tests compare with a slow reference loop, and check the edges of the disc and updates in parts of any size. The writing tests use an emulated writer (`libs/cd/tests/burn_test.cpp`) that checks the order and the size of each WRITE, keeps the cue sheet and the mode page, and reports a full buffer and a busy drive. For track at once, it also answers READ TRACK INFORMATION with link sectors between the tracks, keeps each mode page and checks the close of the session. The image tests (`libs/cd/tests/image_burn_test.cpp`) write two sessions (audio and Mode 1, then CD-ROM XA) to the emulated writer, which answers the next session with the address after the lead-out, the lead-in and the pregap. They check each cue sheet entry, each Write Parameters page, each sector, the zeros of the pregaps, `keep_open`, a drive that puts the next session at another address, and the refusals. The data disc tests (`libs/cd/tests/data_burn_test.cpp`) give the emulated writer the profile of each media (GET CONFIGURATION), an appendable disc and the BG format status. They check the Write Parameters page of a CD (TAO, Mode 1, Multi-session) and of a DVD-R (DAO with RESERVE TRACK, and incremental with fixed packets), no page for DVD+R, BD-R and DVD+RW, the data and the padding of each sector, the track of READ TRACK INFORMATION, each close function, the background format of a new DVD+RW, the refusals, a cancel, the layer break of DVD-R DL and DVD+R DL (SEND DISC STRUCTURE before the first WRITE, the refusals, and the layer boundary and physical format that the emulated writer gives back), and the read-back of the sectors with READ (10) (the emulated writer answers it, and fails on the sectors of `bad_reads`). The copy tests (`libs/cd/tests/copy_test.cpp`) use a disc model that gives the Q sub-channel of each sector (positions, ISRCs, a catalogue number and bad CRCs) for the layout scan, the emulated disc for the rip, and an emulated source drive with BCD Q data and a writer for the whole copy. The verification tests (`libs/cd/tests/verify_test.cpp`) use the emulated disc with shifts of -1300 to 700 samples, a read offset, silence at the start, a sector that reads wrong once, a sector that always reads wrong, and audio that is not on the disc. The CD+G tests (`libs/cd/tests/cdg_test.cpp`) make graphics packs with correct parity, encode them in each of the six forms, and check that the decode and the detection give the same packs. They also check that the parity finds a changed symbol, that the streaming decode gives the same packs as the full decode, and that sectors with no CD+G give no detection. The CD+EG and CD+MIDI tests (`libs/cd/tests/subcode_modes_test.cpp`) decode the four clean-room vectors in `libs/cd/tests/subcode`: a 256-colour picture, a 2-plane mix, a MIDI stream, and graphics with MIDI and one bad pack. They compare the memories, the colour tables, the rendered frames, the MIDI bytes and the MIDI files with the expected values. They also check the MIDI pack layout, the MIDI parser, the MIDI writer and its rate limit, and a CD+G font and scroll. The command tests check the raw READ CD command and the size of the R-W data. The TOC tests read the disc type from point A0h. The read offset tests (`libs/cd/tests/offset_test.cpp`) emulate drives that need corrections from -3000 to 3000 samples, a second pressing, entries of another disc, short tracks, read errors and a drive offset list. The CTDB tests read an answer of the live service, and compare the checksum at shifts of -5880, -1, 0, 7 and 5880 samples with a slow CRC of each window. The CTDB repair tests (`libs/cd/tests/ctdb_repair_test.cpp`) check the format against the CUETools test values, find the shift of rips at -5879 to 5000 samples, repair a burst over one sector and single wrong words with 4 and 8 rows, refuse too many errors in one column, and check the submission form and its body.

The game disc tests (`libs/cd/tests/game_disc_test.cpp`) use an emulated Kreon drive and an emulated LG drive. A separate generator (`nintendo_frames.hpp`) makes the raw frames one bit at a time. No test used a real drive.

The DDP tests (`libs/cd/tests/ddp_test.cpp`) check the DDPID record and each PQ packet of a two-track layout byte by byte, read the PQ variants of other writers and the PQ files that break a rule, and write a fileset to a temporary directory. They then read it back, compare the layout, the CD-TEXT and the audio, and check both checksum files. They also damage the main data, rename the files in lower case, remove the UPC/EAN from the PQ file, change the lead-out, and cancel a write. The MD5 tests use the test values of RFC 1321.

The DDP fuzz tests (`libs/cd/tests/ddp_fuzz_test.cpp`) damage a PQ file 20000 times and the files of a fileset 300 times, with a fixed seed. The changes are random bytes, bytes of the format, cuts, added bytes and copied parts. Each read must give a result or an error. A result with a layout that is not valid must have a warning. A further test names files outside the directory and names that are not UTF-8 in a checksum file. The CI job with AddressSanitizer runs these tests, so it also finds reads out of range.

## Benchmarks

`dc_cd_bench` measures the AccurateRip checksums and the CRC-32 of one second of audio, the decoding of the Q sub-channel of 75 sectors, a secure rip of 10 s of an emulated disc, and the verification of 10 s of an emulated disc with a shift of 30 samples. It also measures the CD+G decode of one minute of R-W data (`BM_DecodeRwMinute`) and the layout detection over the same data (`BM_DetectRwLayout`). For CD+EG and CD+MIDI, it measures one minute of CD+EG packs on a `CdgScreen` (`BM_CdegScreenMinute`), the render of one frame (`BM_CdegRender`), and the scan, MIDI extraction and MIDI file of one minute of dense MIDI (`BM_CdMidiMinute`). It measures the CTDB checksums of one minute of audio (`BM_CtdbAccumulateMinute`) and the CTDB check of three tracks at all 11761 shifts (`BM_CtdbMatchThreeTracks`). `BM_CtdbSyndromesMinute` measures the checksums with the syndromes of the repair data, and `BM_CtdbCheckAndRepair` measures the shift search and the repair of one minute. `BM_FindReadOffsets` measures the key disc search over 12 tracks at all 6001 shifts. For DDP, it measures the MD5 of one second of audio (`BM_Md5`), the PQ file of 99 tracks (`BM_DdpMakePq` and `BM_DdpParsePq`), and the write of a fileset of one minute with its checksum files (`BM_DdpWriteMinute`). `BM_WriteDataDisc16MiB` measures a data write of 16 MiB to an emulated DVD+R (about 7 ms in Debug, with the copy of each sector in the emulated writer). `BM_WriteImageDisc` measures a two-session image of 7200 raw sectors (about 16 MiB) to an emulated CD-R: the cue sheets, the writes and the session closes. `BM_DpmTurns` measures the angle of each sector of a 74-minute CD from 2000 DPM entries (about 9 ms in Debug).

Results on the development container (Clang, Release): one minute of CD+EG packs 3.7 ms, one CD+EG frame 0.17 ms, and one minute of CD+MIDI 4.7 ms. Results on the development container (GCC, Release): MD5 about 108 MiB/s (about 600 times the speed of a CD), the PQ file of 99 tracks 0.13 ms to make and 0.86 ms to read, and a one-minute fileset 245 ms (about 43 MiB/s, with the disk).
