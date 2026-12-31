# dc_fs

`dc_fs` is layer 3 of core. It reads and writes the file systems of discs, disks and image files. It uses `dc_base`, and `dc_formats` for the DSD audio of SACD images. The plan for the full library is in [specs/disc-storage.md](../specs/disc-storage.md).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fs/block_source.hpp` | `BlockSource` (`block_size`, `block_count`, `read`, `read_bytes`), `MemorySource`, `FileSource` and `RangeSource` |
| `deckcast/fs/volume.hpp` | `Volume` (`root`, `list`, `find`, `read`, `walk`), `WalkOrder`, `Entry`, `DateTime`, `Extent` and `ReadLimits` |
| `deckcast/fs/block_sink.hpp` | `BlockSink` (`block_size`, `write`), `MemorySink` and `FileSink` |
| `deckcast/fs/volume_header.hpp` | `VolumeHeader`, `default_header`, `updated_header`, `header_of` and `now_local` |
| `deckcast/fs/iso_builder.hpp` | `IsoBuilder` (`add_folder`, `add_file`, `add_existing_file`, `add_placed_file`, `build`, `plan`, `iso_name`), `IsoBuildOptions`, `UdfRevision`, `BootEntry`, `BootPlatform`, `BootEmulation`, `IsoBuildResult`, `IsoFileBlock`, `FileReader`, `file_reader` and `bytes_reader` |
| `deckcast/fs/iso_session.hpp` | `SessionImport` and `import_session` |
| `deckcast/fs/cd_sector.hpp` | `XaSubheader`, `XaSubmode`, `cd_edc`, `put_cd_parity`, `encode_mode1_sector`, `encode_mode2_form1_sector`, `encode_mode2_form2_sector`, `check_cd_sector`, `scramble_cd_sector`, `BcdAddress`, `bcd_address`, `frames_of`, `to_bcd`, `from_bcd` and `Mode2Form1Sink` |
| `deckcast/fs/sacd.hpp` | `SacdDisc`, `SacdArea`, `SacdTrack`, `SacdFrame`, `read_sacd`, `read_sacd_frames`, `read_sacd_track` and `sacd_text_to_utf8` |
| `deckcast/fs/photo_cd.hpp` | `PcdLevel`, `ImagePacInfo`, `read_image_pac_info`, `PcdPlanes`, `decode_image_pac`, `pcd_upsample`, `PcdColor`, `PcdRgb`, `pcd_to_rgb`, `rotate_rgb`, `parse_info_pcd`, `parse_overview_pcd`, `overview_thumbnail`, `RawSectorSource`, `PhotoCd`, `find_photo_cd` and `read_iso_file` |
| `deckcast/fs/photo_cd_writer.hpp` | `PcdCode`, `PcdHuffmanTable`, `PcdTableSet`, `pcd_kodak_tables`, `check_pcd_table`, `PcdPyramid`, `make_pcd_pyramid`, `ImagePacOptions`, `ImagePacResult`, `encode_image_pac`, `PcdFitted`, `fit_pcd_picture`, `resize_rgb`, `rgb_to_ycc`, `make_image_pac`, `PcdInfoEntry`, `make_info_pcd`, `make_overview_pcd`, `PcdDiscImage`, `PhotoCdDiscOptions`, `PhotoCdDiscResult`, `utc_date` and `write_photo_cd_disc` |
| `deckcast/fs/removable_drive.hpp` | `DriveBus`, `drive_bus_name`, `RemovableDrive`, `list_removable_drives`, `scan_sysfs_drives`, `RawDrive` (`size`, `sector_size`, `write`, `read`, `flush`), `DriveAccess`, `open_removable_drive`, `RawDriveSource`, `MemoryDrive` and `check_raw_range` |
| `deckcast/fs/fat32.hpp` | `FatNode`, `FatReader`, `Fat32Options`, `Fat32Layout`, `plan_fat32`, `Fat32Placement`, `Fat32Report`, `write_fat32`, `fat_short_name`, `fat_needs_long_name`, `fat_short_name_checksum`, `MbrPartition`, `make_mbr`, `no_bios_boot_code`, `bios_mbr_code` and `clear_partition_tables` |
| `deckcast/fs/disc_image.hpp` | `DiscImage`, `DiscLayout`, `ImageTrack`, `ImageSession`, `ImageExtent`, `TrackMode`, `SubFormat`, `ImageFormat`, `open_disc_image`, `detect_image_format`, `open_iso_image`, `open_cue_image`, `write_user_data_image`, `make_q_subchannel`, `pack_subchannel`, `unpack_subchannel`, `cd_crc16`, `lba_to_msf` and `msf_to_lba` |
| `deckcast/fs/dmg.hpp` | `open_dmg`, `open_dmg_source`, `write_dmg`, `DmgOptions`, `DmgCompression`, `DmgChunkType`, `dmg_compression_available`, `DmgOpenOptions`, `dmg_needs_password`, `dmg_encryption_available`, `write_diskcopy42`, `diskcopy42_checksum`, `adc_decompress` and `crc32_of` |
| `deckcast/fs/bin_cue.hpp` | `write_bin_cue` and `format_bin_cue` |
| `deckcast/fs/clonecd.hpp` | `open_clonecd`, `write_clonecd` and `format_ccd` |
| `deckcast/fs/alcohol.hpp` | `open_alcohol` and `write_alcohol` |
| `deckcast/fs/nero.hpp` | `open_nero` and `write_nero` |
| `deckcast/fs/discjuggler.hpp` | `open_discjuggler` and `write_discjuggler` |
| `deckcast/fs/archive.hpp` | `ArchiveFormat`, `ArchiveFork`, `ArchiveEntry`, `ArchiveInfo`, `ArchiveOptions`, `Archive` (`info`, `entries`, `find`, `read`), `open_archive`, `looks_like_archive`, `archive_extensions` and `clean_archive_path` |
| `deckcast/fs/packed_image.hpp` | `PackedFormat`, `detect_packed_format`, `PackedInfo`, `packed_info`, `open_packed_source`, `open_packed_image`, `PackOptions`, `write_packed_image` and `disc_image_of_source` |
| `deckcast/fs/virtual_disk.hpp` | `VirtualDiskFormat`, `detect_virtual_disk`, `VirtualDiskInfo`, `virtual_disk_info`, `open_virtual_disk`, `open_virtual_disk_image`, `VirtualDiskOptions` and `write_virtual_disk` |
| `deckcast/fs/disc_containers.hpp` | `open_blindwrite` and `open_winoncd` |
| `deckcast/fs/isobuster.hpp` | `IbpTrack`, `IbpInfo`, `read_ibp`, `open_ibp`, `IbpWriteOptions`, `write_ibp`, `IbDumpInfo`, `read_ib_dump`, `open_ib_dump`, `write_ib_dump` and `ibp_checksum` |
| `deckcast/fs/scrambled_image.hpp` | `open_scrambled_image` and `kScramLeadInSectors` |
| `deckcast/fs/raw_image.hpp` | `open_gdi_image`, `open_raw_image`, `open_scanned_image`, `find_cd_sync` and `classify_raw_sectors` |
| `deckcast/fs/ewf.hpp` | `EwfImage`, `EwfInfo`, `EwfCase`, `EwfMedia`, `open_ewf`, `verify_ewf`, `write_ewf`, `EwfWriteOptions`, `LogicalEvidence`, `LogicalFileInfo`, `verify_logical`, `logical_sources`, `write_logical`, `ewf_segment_extension` and `is_ewf_file` |
| `deckcast/fs/ntfs.hpp` | `NtfsOptions`, `NtfsLayout`, `NtfsPlacement`, `NtfsReport`, `write_ntfs`, `ntfs_upcase_table` and `ntfs_security_hash` |
| `deckcast/fs/ntfs_reader.hpp` | `NtfsInfo`, `NtfsRun`, `NtfsStream`, `NtfsVolume` (`info`, `root`, `list`, `find`, `read`, `data_stream`, `walk`, `deleted`, `free_space`), `open_ntfs`, `has_ntfs`, `read_ntfs_stream` and `lznt1_decompress` |
| `deckcast/fs/wim_split.hpp` | `WimPart`, `WimSplitOptions` and `split_wim` |
| `deckcast/fs/exfat_reader.hpp` | `ExfatInfo`, `ExfatVolume` (`info`, `root`, `list`, `find`, `read`, `walk`, `deleted`, `free_space`), `open_exfat` and `has_exfat` |
| `deckcast/fs/fat_reader.hpp` | `FatType`, `FatInfo`, `FatVolume` (`info`, `root`, `list`, `find`, `read`, `extents`, `walk`, `deleted`, `free_space`), `open_fat` and `has_fat` |
| `deckcast/fs/fat_image.hpp` | `FloppyFormat`, `floppy_formats`, `find_floppy_format` (by size or name), `FloppyOptions`, `make_floppy_image` and `FatImage` (`open`, `bytes`, `take`, `fat12`, `free_bytes`, `add_file`, `make_folder`, `remove`, `rename`, `set_label`, `set_boot_sector`) |
| `deckcast/fs/pc98.hpp` | `Pc98Geometry`, `Pc98Disk`, `is_d88`, `is_fdi`, `decode_d88`, `encode_d88`, `decode_fdi`, `encode_fdi`, `d88_media`, `pc98_geometry`, `is_pc98_image_file` and `open_pc98_source`: NEC PC-98 floppy images (D88, FDI, HDM) |
| `deckcast/fs/flux.hpp` | `FluxTrack`, `decode_gw_flux`, `encode_gw_flux`, `CellTrack`, `flux_to_cells`, `cells_to_flux`, `MfmTrackLayout` and `encode_mfm_track`: flux timings, bit cells and MFM tracks |
| `deckcast/fs/serial_port.hpp` | `SerialPort`, `read_exact`, `open_serial_port`, `SerialPortInfo` and `list_serial_ports`: raw serial ports on Linux, macOS and Windows |
| `deckcast/fs/greaseweazle.hpp` | `GwCommand`, `GwAck`, `FloppyBus`, `GreaseweazleInfo`, `Greaseweazle`, `list_greaseweazle_ports`, `open_greaseweazle`, `TrackEncoding`, `FloppyTrackGeometry`, `track_geometry`, `amiga_track_geometry`, `encode_track_side`, `FloppyDriveOptions`, `FloppyReport`, `read_floppy` and `write_floppy`: Greaseweazle USB floppy adapters |
| `deckcast/fs/flux_map.hpp` | `FluxMap`, `FluxSideMap`, `FluxSectorSpot`, `FluxSectorState`, `map_mfm_side`, `map_amiga_side`, `add_flux_histogram`, `flux_rpm` and `rotation_cells`: where each sector is on each track side of a flux read |
| `deckcast/fs/kryoflux.hpp` | `KryoFluxStream`, `decode_kryoflux_stream`, `encode_kryoflux_stream`, `is_kryoflux_track_name`, `read_kryoflux_dump`, `write_kryoflux_dump`, `save_kryoflux_image` and `open_kryoflux_source`: KryoFlux stream files |
| `deckcast/fs/scp.hpp` | `ScpImage`, `is_scp`, `is_scp_file`, `decode_scp`, `encode_scp`, `scp_disk_type_name`, `read_scp_image`, `save_scp_image` and `open_scp_source`: SCP flux images |
| `deckcast/fs/msa.hpp` | `MsaDisk`, `is_msa`, `is_msa_file`, `decode_msa`, `encode_msa`, `floppy_geometry`, `is_atari_boot_sector`, `atari_boot_executable` and `open_msa_source`: Atari ST floppy images |
| `deckcast/fs/imd.hpp` | `ImdDisk`, `is_imd_file`, `decode_imd` and `open_imd_source`: ImageDisk files (IMD) |
| `deckcast/fs/hfe.hpp` | `HfeInfo`, `HfeDisk`, `read_hfe_info`, `decode_hfe`, `decode_mfm_track`, `decode_fm_track`, `is_hfe_file` and `open_hfe_source`: HxC Floppy Emulator files (HFE) |
| `deckcast/fs/akai.hpp` | `AkaiFamily`, `AkaiVolume`, `open_akai`, `has_akai`, `akai_name`, `AkaiNewFile` and `make_akai_image`: Akai sampler floppies |
| `deckcast/fs/ensoniq.hpp` | `EnsoniqVolume`, `open_ensoniq`, `has_ensoniq`, `EnsoniqNewFile`, `make_ensoniq_image`, `is_gkh_file` and `open_gkh_source`: Ensoniq sampler and keyboard floppies |
| `deckcast/fs/qdos.hpp` | `QdosInfo`, `QdosFile`, `QdosVolume`, `open_qdos`, `has_qdos`, `qdos_directory_sector`, `QdosNewFile`, `QdosDiskOptions` and `make_qdos_image`: Fairlight CMI floppies |
| `deckcast/fs/cpm.hpp` | `CpmFormat`, `cpm_formats`, `find_cpm_format`, `CpmVolume`, `open_cpm` and `detect_cpm_format`: CP/M disks (IBM 8-inch, Amstrad CPC and PCW); `CpmNewFile` and `make_cpm_image`: new CP/M images |
| `deckcast/fs/recover.hpp` | `RecoveredKind`, `Confidence`, `RecoveredFile`, `read_recovered`, `has_meaningful_data`, `LostFileOptions`, `find_lost_files` and `header_matches` |
| `deckcast/fs/partition.hpp` | `PartitionScheme`, `Partition`, `PartitionTable`, `read_partitions`, `partition_source`, `guid_text`, `parse_guid`, `mbr_type_text`, `gpt_type_text`, `is_extended_mbr_type` and `gpt_crc32` |
| `deckcast/fs/partition_layout.hpp` | `LayoutEntry`, `PartitionKind`, `partition_kinds`, `find_partition_kind`, `gpt_type_of_mbr_type`, `mbr_type_of_gpt_type`, `PartitionLayout` (`make`, `from_table`, `add`, `remove`, `resize`, `move`, `update`, `free_ranges`, `validate`, `converted`, `set_geometry`, `alignment`, `type_text`), `TableWrite`, `TableWriteOptions`, `render_partition_layout` and `write_partition_layout`. See [fs-partitions.md](fs-partitions.md) and [fs-partition-labels.md](fs-partition-labels.md) |
| `deckcast/fs/partition_report.hpp` | `VolumeSignature`, `probe_volume`, `PartitionFinding`, `MbrFacts`, `GptFacts`, `PartitionDetail`, `DiskRegion`, `FoundVolume`, `PartitionScanOptions`, `PartitionReport`, `analyze_partitions`, `partition_report_text` and `partition_report_json`. See [fs-partitions.md](fs-partitions.md) |
| `deckcast/fs/mbr_view.hpp` | `MbrView`, `view_mbr`, `read_mbr_view`, `read_mbr_facts`, `mbr_view_text`, `mbr_view_json`, `hex_dump`, `BootCodeFamily`, `BootCodeMatch`, `KnownBootCode`, `known_boot_codes`, `BootCodeIdentity`, `identify_boot_code` and `boot_code_text`: the MBR viewer with the names of known boot code. See [fs-mbr-view.md](fs-mbr-view.md) |
| `deckcast/fs/volume_check.hpp` | `CheckOptions`, `CheckStats`, `ConsistencyReport`, `can_check_volume`, `check_volume`, `check_ntfs`, `check_fat`, `check_exfat`, `check_ext`, `has_ext`, `check_hfsplus`, `has_hfsplus_volume`, `check_hfs`, `has_hfs_volume`, `consistency_report_text` and `consistency_report_json`: check the structures of an NTFS, FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS, HFS+ or HFSX volume, read-only. `RepairOptions`, `RepairReport`, `repair_warning_text`, `can_repair_volume`, `repair_volume`, `repair_report_text` and `repair_report_json`: repair a FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS+, HFSX or NTFS volume after a confirmation of the data loss. See [fs-check.md](fs-check.md) and [fs-repair.md](fs-repair.md) |
| `deckcast/fs/finding.hpp` | `FindingLevel` and `Finding`: one finding of a partition report or a consistency check |
| `deckcast/fs/volume_format.hpp` | `VolumeKind`, `FormatOptions`, `FormatReport`, `format_volume`, `format_partition`, `ExfatLayout`, `plan_exfat`, `exfat_boot_checksum` and `exfat_upcase_table`. See [fs-partitions.md](fs-partitions.md) |
| `deckcast/fs/volume_resize.hpp` | `ResizeLimits`, `ResizeReport`, `can_resize_volume`, `volume_resize_limits` and `resize_volume`: grow and shrink a FAT12, FAT16, FAT32, exFAT, NTFS, ext2, ext3, ext4, HFS+ or HFSX volume or a Linux swap area in place, and grow an XFS volume. See [fs-resize.md](fs-resize.md) |
| `deckcast/fs/volume_writer.hpp` | `FileDataReader`, `AddFileOptions`, `VolumeWriter` (`add_file`, `make_folder`, `remove`, `rename`, `flush`, `free_bytes`), `open_volume_writer` and `can_write_volume`: add, rename and delete files and folders on a FAT12, FAT16, FAT32, exFAT or NTFS volume in place. See [fs-volume-writer.md](fs-volume-writer.md) |
| `deckcast/fs/mount_block.hpp` | `MountBlock` (`method`, `restore_data`, `stop`), `MountBlockMethod`, `MountBlockOptions`, `can_block_mounts`, `start_mount_block` and `restore_mount_block`: stop the system from mounting new USB drives and memory cards, for forensic work. See [fs-mount-block.md](fs-mount-block.md) |
| `deckcast/fs/file_drive.hpp` | `FileDrive` (`open`, `create`): a `RawDrive` on an image file of a whole drive |
| `deckcast/fs/adfs.hpp` | `AdfsInfo`, `AdfsFile`, `AdfsVolume` (`info`, `root`, `list`, `find`, `read`, `file_info`, `walk`), `open_adfs`, `has_adfs`, `AdfsNewFile`, `AdfsFormat` and `make_adfs_image` |
| `deckcast/fs/amiga.hpp` | `AmigaInfo`, `AmigaFile`, `AmigaVolume` (`info`, `root`, `list`, `find`, `read`, `file_info`, `walk`), `open_amiga`, `has_amiga`, `amiga_protection_text`, `AmigaNewFile`, `AdfOptions` and `make_adf_image` |
| `deckcast/fs/amiga_track.hpp` | `AmigaSector`, `decode_amiga_mfm_track` and `encode_amiga_mfm_track`: the MFM tracks of Amiga disks |
| `deckcast/fs/apple2.hpp` | `Apple2Order`, `Apple2Info`, `Apple2File`, `Apple2Volume` (`info`, `root`, `list`, `find`, `read`, `file_info`, `walk`), `open_apple2` and `has_apple2`: Apple II DOS 3.3 and ProDOS disks; `Apple2NewFile`, `make_dos33_image` and `make_prodos_image`: new Apple II images |
| `deckcast/fs/hfs.hpp` | `HfsInfo`, `HfsFile`, `HfsVolume` (`info`, `root`, `list`, `find`, `read`, `read_resource`, `file_info`, `walk`), `open_hfs`, `has_hfs` and `mac_roman_to_utf8` |
| `deckcast/fs/hfsplus.hpp` | `HfsPlusInfo`, `HfsPlusFile`, `HfsPlusVolume` (`info`, `root`, `list`, `find`, `read`, `read_resource`, `file_info`, `walk`), `open_hfsplus` and `has_hfsplus` |
| `deckcast/fs/udf_reader.hpp` | `UdfInfo`, `UdfVolume` (`info`, `root`, `list`, `find`, `read`, `walk`), `kUnrecordedBlock`, `open_udf`, `has_udf` and `udf_cs0_to_utf8` |
| `deckcast/fs/opera.hpp` | `OperaInfo`, `OperaFile`, `OperaVolume`, `open_opera` and `has_opera`: 3DO discs |
| `deckcast/fs/xdvdfs.hpp` | `XdvdfsInfo`, `XdvdfsFile`, `XdvdfsVolume`, `kXdvdfsPartitions`, `find_xdvdfs` and `open_xdvdfs`: Xbox and Xbox 360 discs |
| `deckcast/fs/nintendo_disc.hpp` | `NintendoDiscKind`, `NintendoDiscInfo`, `NintendoVolume`, `read_nintendo_header`, `has_wii_partitions` and `open_nintendo_disc`: GameCube discs and decrypted Wii partitions |
| `deckcast/fs/disc_keys.hpp` | `DiscKey`, `parse_disc_key`, `read_disc_keys` and `disc_decryption_available`: the keys of the user for encrypted discs |
| `deckcast/fs/encrypted_disc.hpp` | `PartitionedVolume`, `open_wii_disc`, `has_wii_u_disc`, `open_wii_u_disc`, `Ps3Disc` and `open_ps3_disc`: Wii, Wii U and PlayStation 3 discs |
| `deckcast/fs/console_disc.hpp` | `ConsoleSystem`, `ConsoleDiscInfo`, `ConsoleProgram`, `identify_console_disc` and `identify_audio_disc`: the game console of a disc |
| `deckcast/fs/track_volume.hpp` | `TrackVolume`, `wav_sector_header`, `cdxa_sector_header` and `read_raw_sector_file`: tracks and raw sectors as files |
| `deckcast/fs/iso9660.hpp` | `VolumeInfo`, `IsoTree`, `IsoTreeKind`, `IsoOptions`, `IsoVolume` (`info`, `root`, `list`, `find`, `read`, `walk`, `damaged`), `open_iso9660`, `has_iso9660`, `parse_record_date`, `parse_volume_date` and `joliet_to_utf8` |

## Volumes

Each file system reader derives from `Volume`: `IsoVolume`, `UdfVolume`, `HfsVolume`, `HfsPlusVolume`, `FatVolume`, `ExfatVolume`, `NtfsVolume`, `AdfsVolume`, `AmigaVolume`, `Apple2Volume`, `CpmVolume`, `D64Volume`, `EmuE4Volume`, `EnsoniqVolume`, `QdosVolume`, `OperaVolume`, `XdvdfsVolume`, `NintendoVolume`, `TrackVolume` and `LogicalEvidence`. Code that does not need the facts of one file system keeps a `Volume&` or a `std::unique_ptr<Volume>`.

| Member | Use |
| --- | --- |
| `root()` | The root folder |
| `list(folder)` | The entries of a folder. Each reader gives this |
| `read(file, offset, out)` | Bytes of a file. Each reader gives this |
| `find(path)` | The entry of a path such as `/docs/a.txt`. The base class gives it from `list` |
| `walk(visit)` | Calls `visit` for each entry. The base class gives it from `list` |

A reader changes the rules of `find` and `walk` with these protected functions. It overrides `find` or `walk` only when its layout needs a different rule (CP/M user areas, D64 and E-mu E4 names that can contain "/").

| Function | Default | Readers that change it |
| --- | --- | --- |
| `names_match(name, part)` | The bytes are the same | FAT, exFAT, NTFS and the record volumes (see below): the case is not significant |
| `max_depth()` | 64 | The readers with `ReadLimits` give `max_depth` of the limits |
| `walk_order()` | `WalkOrder::depth_first` | ISO 9660, UDF and HFS+: `WalkOrder::folder_first` |
| `can_open(entry)` | `entry.folder` | FAT and exFAT: not a folder with cluster 0. ISO 9660: not a folder without an extent |
| `folder_key(entry)` | `entry.id` | ISO 9660 and UDF: the first block. HFS+: no key, so a folder hard link opens again |
| `too_deep(folder)` | Skip the folder | HFS+: fail with `parse` |

`walk` does not open a folder two times, and does not go deeper than `max_depth()`. When `list` fails, the walk stops and gives the error.

## Block sources

A file system reader reads all data through a `BlockSource`. A source has a block size and a number of blocks, and is read only.

| Source | Use |
| --- | --- |
| `MemorySource` | Bytes in memory. The tests and small images |
| `FileSource` | An image file, such as an ISO file. `FileSource::open(path, 2048)` |
| `RangeSource` | A range of another source: one session of a disc, one partition of a disk, or one track of an image |

One source must be used by one thread at a time.

## ISO 9660, Joliet and Rock Ridge

`open_iso9660(source, options)` reads the volume descriptors from block 16 of the session, to the terminator. It uses the Rock Ridge names when the root folder has the SUSP "SP" entry and `prefer_rock_ridge` is true. Else, it uses the Joliet names when the volume has a Joliet descriptor (levels 1, 2 and 3) and `prefer_joliet` is true. Set `session_start` to open an earlier session of a multisession disc: the descriptors are then 16 blocks after it. The extents of files are absolute block numbers on the source.

One volume can have more than one folder tree, usually over the same file data. `VolumeInfo::trees` lists them in the order of their descriptors, and `VolumeInfo::tree` is the open one. To open a specific tree, set `IsoOptions::tree` to its index. The reader then ignores the two preferences.

| `IsoTreeKind` | The tree |
| --- | --- |
| `iso9660` | The primary volume descriptor, with the ISO 9660 names |
| `rock_ridge` | The same folders, with the Rock Ridge names |
| `joliet` | A Joliet descriptor. A disc can have more than one, for example one with short names and one with long names |
| `enhanced` | The enhanced volume descriptor of ISO 9660:1999 |
| `supplementary` | A supplementary volume descriptor with another character set |

- `list` gives the entries of a folder without "." and "..". It removes the ";1" version from the names. A file of 4 GiB or more has a record for each extent; `list` gives one entry with all extents.
- `find` finds an entry from a path such as `/PHOTOS/IMG_0412.JPG`.
- `read` reads a file from a byte offset, across its extents.
- `walk` visits all entries.

The reader is safe on damaged images. A bad record ends the folder, and `damaged()` is then true. `walk` does not open a folder two times, so a loop in a damaged image ends. `ReadLimits` sets the deepest folder (64), the largest number of entries in one folder (1,000,000) and the largest folder (64 MiB). The fuzz test changes random bytes of a valid image 3000 times.

### Rock Ridge

Rock Ridge (IEEE P1282) keeps POSIX names and attributes in the System Use area of each directory record, as the System Use Sharing Protocol (IEEE P1281) gives it. The reader uses these entries:

| Entry | Use |
| --- | --- |
| SP | Tells that the volume uses SUSP, and gives the bytes to skip at the start of each System Use area. |
| CE | Continues the entries in another block. The reader follows at most 16 continuation areas for one record. |
| NM | The POSIX name. A long name can be in more than one NM entry. |
| PX | The POSIX file mode (type and permissions) in `Entry::mode`. |
| SL | The target of a symbolic link in `Entry::link`, for example `../lib/a.so`. |
| TF | The modification date in `Entry::modified`. |
| CL | A folder deeper than 8 levels that the writer moved. The reader shows it at its real place. |
| RE | The moved folder at its parking place (often `rr_moved`). The reader does not show it there. |

A bad continuation area (outside the volume or past the end of its block) marks the folder as damaged. The entry then keeps its ISO 9660 name. `VolumeInfo::rock_ridge` tells that the reader uses Rock Ridge.

CI checks the reader against genisoimage, which is a black box: `tools/rock_ridge_check.py` makes a tree with deep folders, symbolic links and long names, and `dc_disc_image files` must list the same tree.

### CD-ROM XA files

A directory record can have the CD-ROM XA attributes. The reader puts them in `Entry::xa_attributes` (`XaAttribute`) and `Entry::xa_file`. A file with Form 2 or interleaved sectors has 2324 bytes of data in a sector, so its size in the directory is not its real size. The image browser of `dc_fs_jobs` gives these files as raw sectors.

The reader does not read El Torito at this time. The UDF reader is in its own section.

## Volume headers

`VolumeHeader` holds each identifier and each date of a volume: label, system, volume set, publisher, data preparer, application, the copyright, abstract and bibliographic files, and the creation, modification, expiration and effective dates. A program can set each field.

`dc_fs` does not know the name of the program. The program gives the defaults:

- `default_header("DeckCast Dub 0.2.0", label, now_local())` for a new volume. The preparer and the application are the program. The creation, modification and effective dates are now. The volume does not expire.
- `updated_header(header_of(volume.info()), now_local())` for a change to an existing volume. All fields stay, and the modification date becomes now.

`now_local()` gives the local date and time with the offset from UTC.

## ISO 9660 and Joliet builder

`IsoBuilder` collects files and folders, then `build(sink, options)` writes one volume to a `BlockSink`.

- `add_file(path, size, date, reader)` adds a file. The reader gives the data in order. `file_reader(path)` reads a file on disk, and `bytes_reader(bytes)` reads bytes in memory. `add_folder(path, date)` adds a folder. The parent folders are added when they are not there.
- The builder keeps the date and the time zone of each file and folder. An entry without a date gets no date: the builder does not use the clock.
- `options.header` gives the volume header. ISO 9660 writes the identifiers in upper case, and Joliet keeps them as they are.
- `options.level` is the ISO 9660 level: 1 (8.3 names), 2 (31 characters) or 3. At level 3, a file larger than 0xFFFFF800 bytes gets more than one extent. Levels 1 and 2 refuse such a file.
- `options.joliet` adds a Joliet tree with the full Unicode names, up to 64 characters. Two names that become the same get "~1", "~2" and so on.
- `options.session_start` is the first block of a session on a multisession disc. Block 0 of the sink is that block, and the extents are absolute.
- `options.xa` makes a CD-ROM XA volume. The primary volume descriptor gets "CD-XA001" at byte 1024. Each directory record gets the 14-byte XA system use field: attributes 0x8D55 for a folder and 0x0D55 for a file (Mode 2 Form 1, read and execute for all).
- `options.path_table_blocks` is the least number of blocks for each path table.
- `options.data_align` puts the first file data on a multiple of this number of blocks from the disc start, and `options.data_padding` adds empty blocks after it. The files follow one after the other in the order of `add_file`. A DVD-Video image uses an alignment of 16 (an ECC block) and the padding to put the layer break of a two-layer disc on an ECC block.
- `plan(options)` places the volume as `build` does, but writes and reads nothing. The result gives the first block of each file (`file_blocks`) and the blocks that end a record (`record_ends`): the last block of each file and folder, and the volume descriptor set terminator. Use `plan` when a file must hold the blocks of other files.

## UDF builder

`IsoBuilder` also writes a UDF volume over the same file data. Set `options.udf` to a revision: `UdfRevision::r1_02`, `r1_50`, `r2_00`, `r2_01`, `r2_50` or `r2_60`. With `options.iso9660` true (the default), the result is a bridge volume: systems that read UDF use the UDF tree, and other systems use ISO 9660 and Joliet. With `options.iso9660` false, the volume has UDF alone.

The layout, from the session start:

| Blocks | Contents |
| --- | --- |
| 16 to 18 | The ISO 9660 primary descriptor, the Joliet descriptor and the terminator (bridge only) |
| Next 3 | The volume recognition sequence: BEA01, NSR02 (before UDF 2.00) or NSR03, TEA01 |
| 32 to 47 | The main volume descriptor sequence: primary, implementation use ("*UDF LV Info"), partition, logical volume, unallocated space and terminating descriptors |
| 48 to 63 | The reserve volume descriptor sequence: a copy of the main sequence |
| 64 to 65 | The logical volume integrity descriptor (closed) and a terminating descriptor |
| 256 | The first anchor volume descriptor pointer |
| 257 to the end | Partition 0 (read only): the file set descriptor, a terminating descriptor, one file entry for each file and folder, the file identifiers of each folder, then the ISO 9660 path tables and folders, then the file data. From UDF 2.50 the start is different: see below |
| Last block | The second anchor volume descriptor pointer |

- Each descriptor has a tag with the checksum and the CRC (CRC-16, polynomial 0x1021, start value 0). Descriptor version 2 is for UDF 1.02 and 1.50; version 3 is for UDF 2.00 and 2.01.
- Each file entry uses short allocation descriptors of up to 0x3FFFF800 bytes. A file can have 234 of them in its entry (about 234 GiB). From UDF 2.50, a file uses long allocation descriptors: 117 of them (about 117 GiB).
- A name is OSTA compressed Unicode: 8-bit when each character is below U+0100, else 16-bit. A name of more than 254 8-bit characters or 127 UTF-16 units is refused.
- The root folder has unique ID 0. The other files and folders get unique IDs from 16, in the order of `add_file` and `add_folder`.
- The permissions are read for all on files, and read and execute for all on folders. The hidden flag of `add_file` and `add_folder` sets the hidden bit of the file identifier.
- The volume identifier, the logical volume identifier and the file set identifier are the label of the header. The volume set identifier starts with 16 hex digits from the recording date and the label.
- `options.session_start` gives absolute locations to the descriptors and the partition. The partition starts at block 257 of the session.
- CD-ROM XA (`options.xa`) cannot have UDF.

UDF 2.50 and 2.60 put the file set, the file entries and the folders in a metadata partition:

- The logical volume descriptor has two partition maps: map 0 (type 1) is partition 0, and map 1 (type 2, "*UDF Metadata Partition") is the metadata partition on partition 0. The allocation unit and the alignment unit are 32 blocks. The duplicate flag is set, and there is no metadata bitmap file (0xFFFFFFFF), as the volume is read only.
- Block 0 of partition 0 is the file entry of the metadata file (file type 250). Block 1 is the file entry of the metadata mirror file (file type 251).
- The metadata file starts at block 32 of partition 0. Its size is a multiple of 32 blocks. The mirror file follows it, with the same bytes.
- The file set descriptor, the file identifiers and the root entry point to partition reference 1. The file entry of a file has long allocation descriptors to its data in partition 0.

Sources: ECMA-167 3rd edition (volume and file structure), the OSTA UDF specification revision 2.01, and revision 2.60 for the metadata partition. [ECMA TR/112](https://ecma-international.org/publications-and-standards/technical-reports/ecma-tr-112/) has all the revisions from 1.02 to 2.60. All of these are public specifications. The builder was written from these specifications, not from the code of other UDF programs. The tests read the volumes with a small UDF reader in the test file. It checks each tag, the CRC, the reserve sequence and the file data. Outside the tests, the images were also opened with 7-Zip (all revisions) and pycdlib (1.02 to 2.01; pycdlib does not read the metadata partition).

## Bootable discs

`options.boot` makes a bootable disc as the El Torito Bootable CD-ROM Format Specification 1.0 gives it. Each `BootEntry` has a platform (`x86`, `power_pc`, `mac` or `efi`), an emulation (`none`, the three floppy sizes or `hard_disk`) and the image (`size` and `read`). The image is on the disc but not in the folders. A bootable disc needs ISO 9660; it can also have Joliet and UDF.

- The boot record volume descriptor follows the primary volume descriptor in block 17. Joliet and the terminator follow it.
- The boot catalog and the images come after the folders and before the file data.
- The first entry is the default entry. The validation entry gets its platform and its `id` (up to 24 characters). The other entries get section headers: one header for each run of entries with the same platform, with 0x90, and 0x91 on the last header. A catalog has at most 8 entries. A common disc has a BIOS entry (`x86`) and a UEFI entry (`efi`).
- `load_segment` 0 means the default segment, 0x07C0. With no emulation, `sectors` 0 gives 4 sectors of 512 bytes for `x86` and the whole image (at most 65535 sectors) for the other platforms. An emulated floppy or hard disk loads 1 sector.
- A floppy image must have the exact size: 1,228,800, 1,474,560 or 2,949,120 bytes. The system type of a hard disk entry is the type of the first partition in the master boot record of the image.
- `info_table` writes the boot information table into bytes 8 to 63 of an image with no emulation, as ISOLINUX needs it: the block of the primary volume descriptor, the block of the image, the size of the image, and the 32-bit sum of the words from byte 64.
- `hybrid` writes a master boot record into the first 512 bytes of the image, so that the same image also boots from a USB drive. The ISO 9660 system area is otherwise empty, so the volume does not change.
  - The first UEFI entry becomes an EFI system partition (type 0xEF) over its image.
  - `hybrid_code` is BIOS boot code in the form of the `isohdpfx.bin` file of SYSLINUX. Its first 432 bytes go to the start of the record, and the 512-byte sector of the first BIOS image goes into bytes 432 to 435. Partition 1 is then active, of type 0x17, and covers the whole image. The EFI system partition becomes partition 2.
  - The disk signature at byte 440 comes from the volume label and the size of the image.
  - A hybrid image needs a UEFI entry or the BIOS code. The BIOS code needs a BIOS entry. A hybrid image must start at block 0.

Sources: the El Torito Bootable CD-ROM Format Specification 1.0 (Phoenix and IBM, 1995), and the mechanics sheet of `dub-re-imgburn` for the defaults. Outside the tests, pycdlib read the catalog of a BIOS and UEFI bridge image.

## Files at fixed places

`IsoBuilder::add_placed_file(path, modified, placed)` adds a file whose data the caller writes. The builder writes only the directory record, with the block and the size of `IsoPlacedFile`. On an XA volume, `form2` gives the attributes 0x1555 of a Mode 2 Form 2 file, and `xa_file` is the XA file number. The file must be after the folders and after the data that the builder writes. It can be after the end of the volume, for example in another track. A volume with such a file cannot have UDF. `options.volume_blocks` sets the least size of the volume. The Video CD writer (`dc_vcd`) uses both.

## Multisession discs

A new session of a multisession disc keeps the files of the earlier sessions. The new session has a full set of volume descriptors and folders. Its records of the old files point to the old blocks, so only the new data uses space.

- `IsoBuilder::add_existing_file(path, size, modified, extents)` adds a file of an earlier session. The extents are the blocks on the disc. The sum of their lengths must be the size. The builder writes no data for the file. Each extent must end before `session_start`.
- `import_session(volume, builder)` (`iso_session.hpp`) adds each folder and file of an open volume. Add the new files first: a file with the same path stays, and the old file is counted in `replaced`. Open the old volume with `prefer_joliet`, so that the long names stay.
- A volume with files of an earlier session cannot have UDF.
- Set `session_start` to the first block of the new session: on a disc, the next writable address of the drive.

The tests write two sessions into one image with a gap between them. Session 2 has the new file, the replaced file and the old files. Session 1 still opens as it was.

## Removable drives

`list_removable_drives()` gives the USB drives and memory cards of the system, with the device name, the model, the bus, the size, the sector size and the mounted volumes. It never gives the system drive.

| System | List | Open |
| --- | --- | --- |
| Linux | `/sys/block`: the `removable` file is 1, the device path has `/usb`, or an SD card (`mmcblkN` with `device/type` SD). Loop, RAM, optical, device mapper, RAID and NVMe devices are left out. A drive with a volume at `/`, `/boot`, `/boot/efi`, `/usr`, `/var` or `/home`, or with swap, is the system drive | Unmounts each volume (`umount2`), then opens the device with `O_EXCL`. The size comes from `BLKGETSIZE64` and the sector size from `BLKSSZGET`. At the close, `BLKRRPART` reads the partition table again |
| Windows | `\\.\PhysicalDriveN` for N from 0 to 31: the bus of `IOCTL_STORAGE_QUERY_PROPERTY` is USB, SD or MMC, or the medium is removable. The size and the sector size come from `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX`, which works on a handle without read access, so the list does not need administrator rights. The drive of the Windows folder is the system drive | Locks and dismounts each volume (`FSCTL_LOCK_VOLUME`, `FSCTL_DISMOUNT_VOLUME`), then opens the drive without the system cache. At the close, `IOCTL_DISK_UPDATE_PROPERTIES`, then the volumes are unlocked |
| macOS | Each whole `IOMedia` with its Disk Arbitration description: removable or ejectable media, or an external device. Virtual disks, disk images and optical media are left out. The disk of `/` is the system drive | Unmounts the whole disk with Disk Arbitration, then opens `/dev/rdiskN` |

`open_removable_drive()` opens only a drive of the list. Reads and writes use whole sectors. `scan_sysfs_drives()` is the Linux scan with the paths and the texts as arguments: the tests make a sysfs folder with USB, SD, fixed, loop, optical and empty drives, a drive with swap and a drive with the root volume. `MemoryDrive` is a drive in memory for tests.

With `DriveAccess::read_only`, `open_removable_drive()` does not unmount, lock or dismount the volumes. It opens the device for reads only, and `write()` fails with `unsupported`. Use it to read the partitions and the files of a drive that stays in use. The read still needs the same rights as a write: the `disk` group or root on Linux, and administrator rights on Windows and macOS.

`RawDriveSource` gives a drive to the file system readers as a `BlockSource` of sector-size blocks. A reader asks for few sectors at a time, and each raw read of a USB drive is a command of about 0.2 to 1 ms. The source keeps the last 8 chunks of 64 KiB that it read, so that one command serves 128 reads of 512-byte sectors. A read of 64 KiB or more goes to the drive directly.

## UDF reader

`open_udf()` opens the UDF volume of a source, from ECMA-167 (3rd edition) and the OSTA UDF specification. Windows installation ISOs need it: their ISO 9660 tree has only a `README.TXT`, and the files are in UDF.

- The anchor is at block 256, at the last block, or 256 blocks before the last block. The reader uses the main volume descriptor sequence, or the reserve sequence when the main one is damaged.
- Partition maps of type 1 and the metadata partition of UDF 2.50 and 2.60 are read. Sparable and virtual partitions (packet writing and VAT) give `unsupported`.
- File entries and extended file entries with short, long and embedded allocation descriptors, and allocation extent descriptors that continue a list, are read. An extent that is not recorded reads as zeros (`kUnrecordedBlock`). A small file that its file entry keeps has its bytes in `Entry::data`.
- Names are OSTA compressed Unicode (8-bit or 16-bit) and become UTF-8. Deleted entries and the parent entry are left out. Each tag must have its identifier and a good checksum.
- `UdfVolume` gives the same `Entry` values as `IsoVolume`, with `list`, `find`, `read` and `walk`, and the limits of `ReadLimits`.

The tests read back the volumes of the core builder for each revision from 1.02 to 2.60, with and without ISO 9660, and a volume of a session after block 0. A UDF 1.02 image of `genisoimage` and empty volumes of `mkudffs` were checked as black-box inputs.

## Partition tables

`read_partitions()` finds the partition table of a disk, a memory card or a disk image, and gives each partition as a byte range. `partition_source()` gives the partition as a source of 512-byte blocks for a file system reader. The layouts come from public specifications: the IBM PC partition table convention (MBR and extended boot records), the UEFI Specification, chapter 5 (GPT), and "Inside Macintosh: Devices" (Apple partition map).

- **GPT.** The reader looks for the header at LBA 1 with 512-byte and 4096-byte sectors. It checks the "EFI PART" signature, the header CRC-32, the "my LBA" field and the CRC-32 of the entry array (at most 1 MiB). When the primary header or array is bad, it reads the backup header in the last sector and sets `backup_gpt`. Entries with a zero type GUID are empty. The names are UTF-16LE and become UTF-8. The type text names the common GUIDs (EFI system, Microsoft basic data, Linux, Apple HFS+ and APFS, and others), else it is the GUID.
- **Apple partition map.** Block 0 has the "ER" driver descriptor map with the block size. The map entries ("PM") start at block 1; the first entry gives the number of entries (at most 256). `Apple_Free` and `Apple_Void` entries are left out.
- **MBR.** The sector must end with 55h AAh, each entry must have the flag 00h or 80h, an entry with a type must have a start and a size, and the entries must not overlap. A FAT or NTFS boot sector almost never passes, so a volume without a table gives the scheme `none`. An extended partition (05h, 0Fh, 85h) is a chain of extended boot records: the logical partition is relative to its record, the link is relative to the extended partition. The reader stops at a loop, at a link out of the extended partition and after 128 records. Logical partitions have the numbers 5 and up.
- A GPT is read first, because a GPT disk has a protective MBR (type EEh). A partition that ends after the source is cut at its end.

The tests build each kind of table, a damaged primary GPT, a GPT with 4096-byte sectors, a loop in the extended chain, a FAT32 boot sector without a table, and 200 tables with random damage. CI makes MBR and GPT images with `sfdisk` (a black box) and compares `dc_disc_image partitions` with `sfdisk --json` (`tools/partition_check.py`).

## HFS reader

`open_hfs()` opens an HFS volume (Mac OS Standard), from "Inside Macintosh: Files", chapter 2. Mac CDs and hybrid ISO 9660 and HFS CDs use it.

- The master directory block is at byte 1024 of the volume. The volume starts at byte 0 of the source, or in the first `Apple_HFS` partition of an Apple partition map (as on a hybrid CD). The reader tries the partition map entries in 512-byte steps and in steps of the map block size.
- The reader loads the extents overflow file and the catalog file, and reads all leaf records of the catalog through the chain of leaf nodes. A fork with more than three extents gets the other extents from the extents overflow file.
- Names are Mac Roman and become UTF-8. A `/` in a name becomes `:`, as the Finder shows it, so that each name is one part of a path. Dates are local time from 1904.
- `HfsVolume` gives the same `Entry` values as `IsoVolume`, with `list` (folders first), `find`, `read` (the data fork) and `walk`. `Entry::id` is the catalog node ID. For HFS, `Extent::block` is a byte offset in the source, because an allocation block does not always start at a source block. `read_resource` reads the resource fork, and `file_info` gives the Finder type and creator.
- The invisible Finder flag sets `Entry::hidden`. An HFS volume that wraps HFS+ gives `unsupported`. Use `open_hfsplus()` for it.

The reader is safe on damaged volumes: a broken leaf chain, a bad record offset and a fork that is shorter than its size give `parse`. The tests build volumes with both forks, an extent in the extents overflow file, an Apple partition map and 600 files in many leaf nodes. CI makes a hybrid image of 400 files with `genisoimage -hfs` (a black box) and compares `dc_disc_image hfs-files` with the source tree (`tools/hfs_check.py`).

## HFS+ reader

`open_hfsplus()` opens an HFS+ or HFSX volume (Mac OS Extended), from Apple Technical Note TN1150 "HFS Plus Volume Format". Mac hard disks, Mac OS X install discs and most DMG files use it.

- The volume header is at byte 1024 of the volume. It has the signature "H+" (HFS+) or "HX" (HFSX, which can compare names with case). The volume starts at byte 0 of the source, inside an HFS wrapper (the HFS master directory block points to the embedded volume), or in a partition of an Apple partition map, a GPT or an MBR.
- The reader reads the catalog B-tree and the extents overflow B-tree. It finds the records of a folder with a search from the index nodes, then reads the leaf nodes in their chain while the parent ID is the same. It keeps a small cache of nodes. A fork with more than eight extents gets the other extents from the extents overflow file.
- Names are UTF-16 and become UTF-8. A `/` in a name becomes `:`, as the Finder shows it. The reader does not change the Unicode form: HFS+ keeps names decomposed (NFD).
- A file hard link (Finder type "hlnk", creator "hfs+") reads the data of its node "iNode<N>" in the private folder. A folder hard link ("fdrp", "MACS") lists the folder "dir_<N>". The two private folders are not shown. A symbolic link gives `Entry::link` from its data fork.
- `HfsPlusVolume` gives the same `Entry` values as `IsoVolume`, with `list` (folders first), `find`, `read` (the data fork) and `walk`. `Entry::id` is the catalog node ID. `read_resource` reads the resource fork, and `file_info` gives the Finder type, creator and flags, the resource fork size and the hard link and compression flags.
- `HfsPlusInfo` gives the label (from the thread record of the root folder), the block size and counts, the dates, and the HFSX, case-sensitive, journaled and wrapped flags.
- The reader does not replay the journal. It reads the volume as the last clean write left it. It does not read files that macOS compressed (decmpfs): TN1150 does not describe that format, so a read of such a file gives `unsupported`.

The reader is safe on damaged volumes: a node size that is not valid, a bad record offset, a loop in the leaf chain, a tree that is too deep and a fork that is shorter than its size give `parse`. The tests build volumes with both forks, fragmented forks in the extents overflow file, hard links, folder links, symbolic links, HFSX, an HFS wrapper and an MBR partition. On macOS, CI makes HFS+, journaled HFS+ and HFSX images with `hdiutil` (a black box), with no partition map, a GPT and an Apple partition map, and compares `dc_disc_image hfsplus-files` with the source tree (`tools/hfsplus_check.py`).

## HFE floppy images

`decode_hfe()` reads an HFE file of the HxC Floppy Emulator and gives the sectors of its disk as a flat image. The layout comes from the public document "HFE HxC Floppy Emulator file format" (revision 3.1). An HFE file holds the bit cells of each track, not the sectors.

- The header has the signature "HXCPICFE" (HFEv1 and HFEv2) or "HXCHFEV3" (HFEv3), the tracks, the sides, the track encoding, the bit rate and the offset of the track list. `read_hfe_info()` reads it.
- The track list gives the offset (in 512-byte blocks) and the length of each track. The data of a track is in 512-byte blocks: 256 bytes of side 0, then 256 bytes of side 1. The cells go with the least significant bit first.
- HFEv3 tracks hold opcodes: no operation (F0h), index (F1h), bit rate (F2h and a byte), skip bits (F3h and a count) and random (F4h). The reader removes them before it decodes. Some writers put the opcode bytes in the reverse bit order. Both orders are illegal MFM, so the reader accepts both.
- `decode_mfm_track()` decodes ISO/IBM MFM: the A1h sync marks (cells 4489h), the sector header (FEh, cylinder, head, sector, size code, CRC) and the data (FBh, or F8h for deleted data, then the data and the CRC). The CRC is CRC-16/CCITT with the start value FFFFh over the sync marks, the mark and the bytes.
- The image has the sectors cylinder by cylinder and side by side, from the lowest sector number found: 1 on PC disks, 0 on Ensoniq disks. The sector size is the most common size. A sector that no track holds with good CRCs is zeros in the image and is counted in `missing`. Sectors with a bad CRC are in `bad_sectors`.
- `open_hfe_source()` reads an HFE file and gives the image as a source of 512-byte blocks (or of the sector size), which the other readers open: FAT, Ensoniq and the E-mu E4 disks.
- `decode_fm_track()` decodes ISO/IBM FM, which 8-inch disks of single density have. An FM mark has missing clock cells: the sector header is F57Eh, the data is F56Fh and the deleted data is F56Ah. The CRC starts with FFFFh over the mark and the bytes. Some files store FM at two times its cell rate, with an empty cell before each cell. The decoder looks for the marks at both rates.
- When side 1 continues the sector numbers of side 0 (for example 27 to 52), each side starts at its own lowest number.
- ISO/IBM MFM and FM are decoded. A header that gives "unknown" encoding (FFh) is decoded as MFM. Amiga MFM gives `unsupported`.

The tests write HFEv1 and HFEv3 files of PC, Ensoniq and Akai geometries with `tests/hfe_writer.hpp`, with opcodes in both bit orders and with a bad data CRC. CI encodes random PC, Akai and Ensoniq images as HFEv1 and HFEv3 files with `gw convert` of Greaseweazle (a black box), and `tools/hfe_check.py` checks that `dc_disc_image hfe` gives the same images. `dc_disc_image hfe HFE [OUTPUT]` writes the geometry, the missing and bad sector counts, the size and the hash of the image, and can write the image to a file. `BM_HfeDecode` decodes a 1440 KiB floppy and `BM_HfeDecodeFm` an 8-inch FM floppy. A local check on 56 HFE files of Fairlight CMI disks gave the same bytes as the raw images of these disks.

## ImageDisk files

`decode_imd()` reads an ImageDisk file (.imd) and gives its sectors as a flat image. The layout comes from a study of public images that exist as IMD files and as raw images of the same disks. No program source was read.

- The file starts with a text line ("IMD ", the version and the date) and a comment. The byte 1Ah ends the text.
- Each track side is a record: the mode (0 to 2 is FM, 3 to 5 is MFM), the cylinder, the head, the count of the sectors, the size code, the map of the sector numbers, and the optional maps of the cylinder numbers and head numbers.
- A type byte starts each sector. Type 0 has no data. An odd type has all the bytes, and an even type has one byte that fills the sector. Types 5 to 8 had a data error. The image holds their data, and `errors` counts them.
- `missing` counts the sectors that the file does not hold. They are zeros in the image.
- `open_imd_source()` gives the image as a source, which the other readers open.

The tests write IMD files with `tests/imd_writer.hpp`: FM and MFM, sectors out of order, the optional maps and files that end too early. A local check on 70 IMD files gave the same bytes as their raw images. The benchmark is `BM_ImdDecode`.

## NEC PC-98 floppy images

`pc98.hpp` reads and writes the floppy images of the PC-98 and PC-88 emulators. The layouts come from the prose format notes of pc98.org (D88 and HDI/FDI). No emulator source was read.

- D88: a header of 688 bytes (or 672 bytes in old files) with the name, the write protect byte, the media byte (2D, 2DD, 2HD, 1D, 1DD), the size of the disk and the offsets of the tracks. Each sector has a header of 16 bytes (C, H, R, N, the sectors of the track, the density, the deleted data mark, the status of the controller and the size of the data) and its data. The sectors are in the order of the read, so `decode_d88()` puts each sector in place by its ID. The size of the data in the header is often wrong: the reader takes it only when the next sector header follows it, else it takes the size that N gives. It counts the sectors with a controller error and the missing sectors. A file can hold more than one disk; the reader reads the first.
- FDI (Anex86): a header of 32 bytes or more with the drive type, the sizes of the header and the data, and the geometry. The sectors follow in order. `encode_fdi()` writes a header of 4096 bytes, as Anex86 does.
- HDM: the sectors of a 1.2 MB disk in order (77 cylinders, 2 sides, 8 sectors of 1024 bytes). `is_pc98_image_file()` takes a `.hdm` file of that size.
- `open_pc98_source()` gives the sectors as a source with blocks of the sector size, which the FAT reader opens (PC-98 disks have FAT12 with sectors of 1024 bytes). `pc98_geometry()` reads the geometry of an image from its boot sector, for `encode_d88()` and `encode_fdi()`.

The tests encode and decode D88 and FDI images of a 1.2 MB disk, read a D88 file with sectors out of order, a wrong data size, a bad sector, a missing sector, the old header and a second disk, and open FAT disks in D88, FDI and HDM files. No image from a real disk was tested yet. `BM_D88Decode` decodes a D88 image of a 1.2 MB disk.

## Commodore 1541 disks (D64)

`open_d64()` opens a Commodore 1541 disk image (D64), from the public description "D64 (Electronic form of a physical 1541 disk)" by Peter Schepers.

- A D64 file holds the 256-byte sectors of the disk, track by track. Tracks 1 to 17 have 21 sectors, 18 to 24 have 19, 25 to 30 have 18 and 31 to 40 have 17. The four sizes are 174848 bytes (35 tracks), 175531 bytes (35 tracks and one error byte for each sector), 196608 bytes (40 tracks) and 197376 bytes (40 tracks with error bytes). A dump with a few sectors more than 35 tracks reads as 35 tracks. Give the reader a source with 1-byte blocks, so that it sees the exact size.
- Sector 18/0 holds the block availability map (BAM), the disk name, the ID and the DOS type. The directory starts at 18/1 and follows its sector chain, with 8 entries of 32 bytes in each sector. A scratched entry is counted in `D64Info::deleted` and not shown.
- A file is a chain of sectors. The first two bytes of a sector give the next track and sector. Track 0 marks the last sector, and its second byte gives the last used byte. A chain that loops or leaves the disk gives an empty file, and the other files stay.
- `D64Volume` gives the same `Entry` values as `IsoVolume`, with `list` (in the order of the directory), `find`, `read` and `walk`. The name gets the file type as its extension, for example `GAME.prg`. `file_info` gives the type byte, the locked and closed flags, the first sector, the size in blocks and the PETSCII name.
- `read_sector` reads any sector by its track and sector, and `error_byte` gives its error byte. Devices that write their own layout on 1541 disks, such as the E-mu SP-12 drum machine, need them: their directory is empty.

- `make_d64_image()` makes a new 35-track image with a disk name, a two-character ID and `D64NewFile` files (a name of up to 16 characters, the type SEQ, PRG or USR, and the bytes), as a 1541 formats and saves them. The BAM at 18/0 has the DOS type "2A". The directory starts at 18/1 and uses the sectors of track 18 with an interleave of 3. The sectors of each file come from the tracks next to track 18 out (17, 19, 16, 20 and on), with an interleave of 10 on a track. An empty file takes one sector. Small letters in a name become capitals. It refuses a name that is too long or not printable ASCII, another file type, two files with one name, more than 144 files, and files that do not fit in 664 blocks of 254 bytes.

CI writes 1541 disk images with `c1541` of VICE (a black box) and compares `dc_disc_image d64-files` with the files (`tools/d64_check.py`). In the other direction, `dc_disc_image d64-make` makes an image, `c1541` reads each file with the same bytes, and the `validate` command of `c1541` (which makes the BAM again from the files) does not change the image.

## Acorn ADFS disks

`open_adfs()` opens the ADFS file system of the BBC Micro, the Master and the RISC OS computers (Archimedes and later), as in ADF, ADL and hard disk images. The layout comes from public prose descriptions only: the ADFS structure notes of mdfs.net, the E format design document of Acorn (1990), and the FileCore chapter of the RISC OS Programmer's Reference Manual. No program source was read.

- An image holds the logical sectors in order. Formats S (160 KB), M (320 KB) and L (640 KB) have 256-byte sectors; D, E and F (800 KB, 800 KB and 1.6 MB) have 1024-byte sectors. Give the reader a source with blocks of 1, 256, 512 or 1024 bytes.
- Old map (S, M, L, D and old hard disks): sectors 0 and 1 hold the free space list, the size, the disk name (interleaved), the disk identifier and the boot option. The reader checks the check byte of each sector. The two descriptions give different start values for the sum (255 and 0), so the reader takes either and the writer uses 255. A file is one run of sectors.
- New map (E, F and new hard disks): the map is one zone for each sector, with a zone check byte and a cross check. Each object of the stream of bits has an ID (the file number) and ends at a set bit. The reader collects the fragments of each file number in the order of the manual (from the zone of the number, the middle zone for number 2). A disc address of a directory entry gives the file number and the sector in a shared fragment. The disc record is in zone 0, or in the boot block at byte C00h of an F disk or a hard disk. The descriptions do not agree on whether the 32 header bits of each zone take disk space; for a map of more than one zone the reader takes the reading that gives good zone check bytes and a root directory.
- Directories are 1280 bytes ("Hugo", 47 entries) or 2048 bytes ("Hugo" or "Nick", 77 entries). The reader checks the sequence number and the mark at both ends. The access bits are in bit 7 of the name bytes (small directories) or in the last byte of each entry (large directories). A load address FFFtttddh gives the RISC OS file type and the date (centiseconds from 1900), which is `Entry::modified`.
- A "/" in a RISC OS name is given as "." (for example "Read.Me"). The directories with a name heap of RISC OS 4 ("SBPr") fail with `unsupported`.
- `AdfsVolume` gives the same `Entry` values as `IsoVolume`, with `list` (directory order), `find` (case is ignored), `read` and `walk`. `file_info` gives the load and execution addresses, the access bits, the file type and the date. `info()` gives the format letter, the map, the label, the size and the map parameters.

`make_adfs_image()` makes an S, M, L or D disk (old map) or an E disk (new map of one zone, 15-bit IDs, 128 bytes for each map bit) with files and folders, the file types and the dates. The directories get their check bytes. The tests read the images of the writer. No real ADFS disk and no black-box ADFS tool checked the reader or the images yet. The benchmark is `BM_AdfsOpenRead` (an E disk of 12 files).

## Amiga disks (ADF)

`open_amiga()` opens the AmigaDOS file systems OFS and FFS (DOS\\0 to DOS\\5), as on Amiga floppy disks and ADF images. The layout comes from public prose descriptions of AmigaDOS only.

- An ADF file holds the 512-byte blocks of the disk in order: 901120 bytes (1760 blocks) for a double-density disk and 1802240 bytes (3520 blocks) for a high-density disk. Give the reader a source with blocks of 1 or 512 bytes.
- The boot block starts with "DOS" and a flags byte: bit 0 is FFS, bit 1 international names, bit 2 the directory cache. The long-name types DOS\\6 and DOS\\7 fail with `unsupported`.
- The root block is in the middle of the volume. Each folder header has a hash table of 72 entries, and the reader follows each hash chain. It refuses a chain that loops or leaves the volume.
- A file gets its data blocks from its header and its extension blocks. An FFS data block holds 512 bytes of the file; an OFS data block holds 488 bytes after a header of 24 bytes. Each `Entry` has the extents of its bytes in the image.
- `AmigaVolume` gives the same `Entry` values as `IsoVolume`, with `list` (sorted by name), `find` (case is ignored), `read` and `walk`. `file_info` gives the header block, the type, the protection bits and the comment. `amiga_protection_text()` shows the bits as AmigaDOS does, for example `----rwed`. `info()` gives the label, the flags, the dates and the free blocks from the bitmap.
- A hard link to a file reads the data of its target. A hard link to a folder shows as an empty folder. A soft link gives its target in `Entry::link`.

`make_adf_image()` makes a new OFS or FFS image of 1760 or 3520 blocks with files and folders: the boot block (not bootable), the root, one bitmap block and the hash chains. The tests read a disk made by hand from the byte offsets of the description, and the images of the writer. No black-box Amiga tool checks the images yet.

`amiga_track.hpp` reads and writes the MFM tracks of Amiga disks, from public prose descriptions of the Amiga disk format. `decode_amiga_mfm_track()` finds each pair of sync words 4489h and decodes the info long (the track number, the sector number and the sectors before the gap), the label, the two checksums and the 512 data bytes from their odd and even bits. `encode_amiga_mfm_track()` writes 11 sectors on 100000 cells (double density) or 22 sectors on 200000 cells (high density). The flux readers (KryoFlux, SCP) try the ISO/IBM sectors first; when the first track has none, they read Amiga tracks and give an ADF image. An HFE file with the Amiga MFM encoding (or an unknown encoding and no ISO/IBM sectors) also gives an ADF image. The tests write ADF images as SCP and HFE files of both densities and read them back.

## Apple II disks (DOS 3.3 and ProDOS)

`open_apple2()` opens the Apple II file systems DOS 3.3 and ProDOS. The layouts come from public prose descriptions only (the DOS 3.3 and ProDOS technical reference manuals and the 2MG format notes).

- A 5.25-inch image (143360 bytes: 35 tracks of 16 sectors of 256 bytes) holds its sectors in DOS order (`.dsk`, `.do`) or in ProDOS order (`.po`). The reader finds the order from the volume structures: the ProDOS key block, or the DOS 3.3 catalog chain. A 3.5-inch disk (800 KB) or a hard disk image is read as ProDOS blocks in order. A 2MG file (header "2IMG") gives the order and the data offset; a 2MG file of nibbles fails with `unsupported`.
- DOS 3.3: the VTOC (track 17, sector 0), the catalog chain, and the track/sector lists of each file. A deleted entry is not shown. A file reads as its sectors without change, cut to the length of its header: binary files (B) keep their 4-byte header (address and length), BASIC files (A, I) their 2-byte length, and text files (T) end at the first 00h. A name gets `_` for each `/`.
- ProDOS: the directory blocks from block 2, subdirectories, seedling, sapling and tree files, the data fork of an extended file, the dates and the bitmap. A block pointer 0 reads as zeros.
- `Apple2Volume` gives the same `Entry` values as `IsoVolume`, with `list` (in the order of the directory), `find` (case is ignored), `read` and `walk`. `file_info` gives the file type and its name (for example `B` or `SYS`), the ProDOS auxiliary type, the lock and the storage type.

The tests make ProDOS and DOS 3.3 disks by hand from the byte offsets of the manuals, in both sector orders and in a 2MG file. No disk from a real Apple II was read yet, and no black-box Apple II tool checks the reader yet.

`make_dos33_image()` and `make_prodos_image()` make new Apple II images from a list of `Apple2NewFile` values, in either sector order. They use the same manuals.

- DOS 3.3: a 5.25-inch disk with a volume number. The VTOC and a catalog of 15 sectors (105 files) are on track 17. Files go on tracks 18 to 34 first, then on tracks 16 down to 3, from the last sector of each track. Each file has a chain of track/sector lists of 122 pairs. Tracks 0 to 2 are marked as used, but they hold no DOS, so the disk does not start the computer. The data of a file is kept as it is, so a B or A file must start with its header.
- ProDOS: 280 blocks (5.25-inch), 1600 blocks (3.5-inch) or up to 65535 blocks. DOS order is only for 280 blocks. The volume directory takes blocks 2 to 5 (51 entries), and the bitmap follows. A folder is a subdirectory with one block for each 12 entries. A file of 1 block is a seedling, up to 256 blocks a sapling, and larger a tree. All dates are the date given. Blocks 0 and 1 hold no boot code.
- The source tables of the sector orders are in `apple2_layout.hpp`, which the reader and the makers share.

The tests make images, open them with `open_apple2()` and compare each file. No Apple II tool is on the list of black-box validators, so no outside tool checks the makers.

## E-mu E4 volumes

`open_emu_e4()` opens a volume of the E-mu E4 samplers (EOS: E4, E4X, E4XT, E6400, E-Synth, Emulator 4 and the Ultra series), as on the E-mu sound library CD-ROMs. No public description of this format exists. The layout comes from a black-box study of library CD-ROMs that the requester owns. No program source was read, and no library data is in the repository.

- The volume has blocks of 512 bytes. Block 0 starts with "EMU3" and has 32-bit little-endian fields: the blocks of the volume, the start and the length of the folder table, of the file table and of the cluster map, the first block of the data, the clusters, and the blocks in each cluster (2048 on the CD-ROMs: 1 MiB). On a CD-ROM, four blocks are in each 2048-byte sector.
- A folder entry has 32 bytes: the name (16 bytes) and up to 7 blocks of the file table that list the files of the folder.
- A file entry has 32 bytes: the name, the number in the folder, the first cluster, the clusters, the blocks in the last cluster, the bytes in the last block, and a type of 4 characters. The size is (clusters - 1) × cluster size + (blocks - 1) × 512 + bytes.
- The cluster map has a 16-bit entry for each cluster: the next cluster of the file, or 7FFFh for the last one. Cluster 1 starts at the first data block.
- `EmuE4Volume` gives the folders in the root and the files in the folders as `Entry` values, with `list`, `find`, `read` and `walk`. A file name gets the extension of its type: ".E4B" for a bank ("E4B0"). `file_info` gives the type and the clusters. `formats::read_emu_bank()` reads the presets and the samples of a bank.

The reader is safe on damaged volumes: tables that are not in order give `parse`, and a file entry with a bad size or a cluster chain that ends early or leaves the map is left out. The tests write volumes with `tests/emu_e4_image.hpp`, with a file in clusters out of order, through 512-byte and 2048-byte sources. `dc_disc_image e4-files IMAGE` lists a volume and `dc_disc_image e4-bank E4B [FOLDER]` lists a bank and writes its samples as WAV files. Local checks on the requester's Producer Series CD-ROM found 2 folders and 17 banks; the samples of three banks decode to stereo sounds at 44.1 kHz with the correct pitch steps.

## Ensoniq disks

`open_ensoniq()` opens a floppy disk of the Ensoniq EPS, EPS-16 Plus, ASR-10, ASR-88, VFX-SD and SD-1 samplers and keyboards. The layout comes from the public description "Ensoniq Floppy Diskette Formats" by Gary Giebler.

- The disk has 512-byte blocks: 1600 on a double density floppy, 3200 on a high density ASR floppy. Block 1 is the device ID block. It has the geometry, the block count, the EPS-16 Plus label and the signature "ID". Block 2 is the operating system block. It has the free block count, the family (EPS or VFX) and the signature "OS".
- The main directory is in blocks 3 and 4. A directory has 39 entries of 26 bytes: the type, the name, the size in blocks, the contiguous blocks and the first block. A folder (type 2) has a directory of 2 blocks. The pointer to the parent folder (type 8) is not shown.
- The file allocation table starts at block 5, with 170 entries of 3 bytes in each block. The reader reads the contiguous blocks of a file first, then follows the table.
- `EnsoniqVolume` gives the same `Entry` values as `IsoVolume`, with `list`, `find`, `read` and `walk`. `file_info` gives the Ensoniq type and the blocks, and `ensoniq_type_name()` gives the name of a type. A VFX-SD file has its size in bytes; an EPS file has its size in blocks.
- The reader reads the files as they are. It does not change the instruments or banks into WAV files. `formats::open_ensoniq_instrument` reads the samples of an instrument file.
- `make_ensoniq_image()` makes the image of an EPS, EPS-16 Plus or ASR floppy with files in the main directory. The first directory entry stays free for the system. The disk has no system. `formats::encode_ensoniq_instrument` makes the instrument files. The images were not tested on a sampler. The benchmark is `BM_EnsoniqMake`.
- A GKH image (the "Goh King Hock" format) has a short tagged header before the blocks. `gkh_data_offset()` finds the blocks: the header starts with "TDDFI", byte 6 is the number of tags, the tags of 10 bytes start at byte 8, and the tag 0Bh holds the offset of the blocks at its byte 6 (32 bits, least significant byte first). `is_gkh_file()` checks the magic and `open_gkh_source()` gives the blocks as a source of 512-byte blocks. The header layout comes from a black-box study of public GKH images that are also kept as raw images. The Giebler EDE, EDA and EDT images are not read yet.

The reader is safe on damaged disks: a bad block size, a file that starts outside the disk and a short FAT chain give `parse`. A damaged directory entry is left out, and the other entries stay. The tests build EPS and VFX-SD disks with contiguous files, files in parts, folders and damaged entries. `dc_disc_image ensoniq-files FLOPPY` lists a disk.

`detect_image_format()` gives `iso` (a plain file of sectors) for a floppy image file with the extension .img, .ima, .vfd, .flp, .dsk or .st (Atari ST) when the file is whole 512-byte sectors and has no other format. Then the image browser of Dub finds the file system of the floppy (FAT or an Ensoniq disk).

## Akai floppies

`open_akai()` opens a floppy disk of the Akai S900, S950, S1000, S1100, S2000, S2800, S3000 and S3200 samplers. No public description of this format was found. The layout comes from a black-box study of the public Akai factory library disks on the Internet Archive (S900 disks of the SL500 library, S950 disks of the SL5000 library, S1000 disks of the SL1000 library, and S3000 factory disks). No program source was read.

- The disk has blocks of 1024 bytes: 800 on a double density floppy, 1600 on a high density floppy.
- The directory is at byte 0: 64 entries of 24 bytes. An entry has the name (bytes 0 to 11), the file type (byte 16), the size in bytes (bytes 17 to 19) and the first block (bytes 20 and 21). Type 0 is an empty entry.
- The file allocation table is at byte 600h, with a 16-bit value for each block: the next block of the file. On an S900 disk 8000h ends a file, and the first entries are 0. On an S1000 disk C000h ends a file, and 4000h marks the blocks of the system: 4 on a double density floppy and 5 on a high density floppy. The reader finds the family from the first entry.
- An S3000 disk marks 17 system blocks in the FAT. Its directory is at byte 1400h, after the FAT, with 512 entries. The reader finds this layout (`AkaiFamily::s3000`) from the count of system blocks.
- An S900 name has 10 ASCII characters. An S1000 name has 12 characters in the Akai code: 0 to 9 are the digits, 10 is a space, 11 to 36 are A to Z, then "#", "+", "-" and ".". `akai_name()` decodes it.
- The S900 types are capitals: "S" sample, "P" program, "O" overall settings, "D" drum settings. The S1000 types are lowercase: "s" sample, "p" program, "d" drum settings, "x" effects, "q" cue list, "t" take list, "m" multi. On an S3000 disk most types also have bit 7 set: F3h is a sample, F0h a program, EDh a multi.
- `AkaiVolume` gives all the files in the root folder, with `list`, `find` (case is not significant), `read` and `walk`. `file_type` gives the type byte. `formats::open_akai_sample` reads a sample file.
- `has_akai()` checks the size, the FAT and asks for one file or more.
- `make_akai_image()` makes the image of an S900, S1000 or S3000 floppy with files, one after the other. An S1000 or S3000 disk gets a label. The disk has no system. `formats::encode_akai_sample` makes the sample files.

The reader is safe on damaged disks: a file whose chain leaves the disk, or ends before its size, is left out, and the other files stay. The tests write S900, S1000 and S3000 disks with `tests/akai_disk_writer.hpp`, with chains in reverse order of the blocks and a damaged entry. Local checks on seven factory library disks (three S900, two S950 and two S1000) and three S3000 disks found all the programs and samples. The images of `make_akai_image()` were not tested on a sampler. The benchmark is `BM_AkaiMake`.

## Fairlight CMI disks

`open_qdos()` opens an 8-inch floppy disk of the Fairlight CMI Series I, II and IIx. The CMI runs QDOS, which keeps its files as Motorola MDOS does. The layout comes from chapter 24 and appendix G of the public "MDOS 3.0 User's Guide" of Motorola. It was checked with public images of CMI disks. No program source was read. All the values are most significant byte first.

- The disk has 77 cylinders with 26 sectors of 128 bytes on each side, on one side (256256 bytes) or two (512512 bytes). A cluster is 4 sectors.
- Sector 0 is the disk ID: the name, the version, the revision, the date and the user. Sector 1 is the cluster allocation table, with one bit for each cluster. Sector 2 is the table of the clusters that must not be used.
- Sectors 3 to 22 are the directory: 160 entries of 16 bytes. An entry has a name of 8 characters, a suffix of 2 characters, the first sector and the attributes.
- A hash of the name and the suffix gives the directory sector where the system starts to look for a file. `qdos_directory_sector()` calculates it. The system stops at the first entry that was never used, so a writer must follow the hash.
- The first sector of a file is its retrieval information block. It has the clusters of the file in segments, and the number of the last sector. The data starts in the next sector.
- `QdosVolume` gives all the files in the root folder, with the name "NAME.SX" and sorted by name. `file_info` gives the attributes and the first sector. `info()` gives the label, the date, the user and the free clusters.
- `has_qdos()` checks the size, the ID, the end of the allocation table and the names of the directory.
- `make_qdos_image()` makes a disk with files. The disk has no system, so the CMI cannot start from it. Put it in the second drive.
- The disks of the CMI Series III have another file system. They are not read.

Some suffixes are VC (a voice), CO (a control file), IN (an instrument) and SQ (a keyboard sequence). `formats::open_cmi_voice` reads a voice.

The reader leaves out a file with a damaged block, and the other files stay. The tests check the hash with names of real disks, disks with one side and two sides, files in parts, deleted entries, full directory sectors and damaged disks. Local checks on 129 public images opened all of them, and the hash found the directory sector of each of their 3871 files. The images of `make_qdos_image()` were not tested on a CMI. The benchmarks are `BM_QdosOpenRead` and `BM_QdosMake`.

## Record volumes and shared extent reads

`read_byte_extents()` reads the bytes of a file whose `Extent::block` values are byte offsets in a source. `kHoleExtent` marks an extent of zeros that is not stored.

`RecordVolume<Facts>` (`deckcast/fs/record_volume.hpp`) is the base class of the readers that keep all entries in a table in memory: `AdfsVolume`, `AkaiVolume`, `AmigaVolume`, `Apple2Volume`, `CpmVolume`, `D64Volume`, `EmuE4Volume`, `EnsoniqVolume`, `NintendoVolume`, `OperaVolume`, `QdosVolume` and `XdvdfsVolume`. Each record holds the entry and the facts of the file system (`AdfsFile`, `D64File` and so on). The base class gives:

| Member | Use |
| --- | --- |
| `read(file, offset, out)` | Reads through the byte extents with `read_byte_extents()` |
| `file_info(entry)` | The facts of a record. It fails with `invalid_argument` for the root and for an entry of another volume |
| `list(folder)` | The kids of a folder, in the order of the directory. A reader with another folder layout overrides it |
| `names_match(name, part)` | The case of ASCII letters is not significant |
| `add_record(folder, record)` | Protected. Adds a record to a folder of a tree, gives it the next ID, and returns the ID |
| `record_index(entry)` | Protected. Entry::id - 1 by default; E-mu E4 overrides it for its file IDs |

A new reader of this kind derives from `RecordVolume`, fills `records_` (and `root_kids_` and `Record::kids` for a tree), and gives only what is different for its file system.

### Shared helpers in the sources

The sources of `dc_fs` keep each low-level helper in one place. A reader or a writer uses these and does not make its own copy:

| File | Helpers |
| --- | --- |
| `src/le_bytes.hpp` | The byte-order helpers of `dc_base` (`deckcast/base/byte_order.hpp`) in `dc::fs::detail` |
| `src/text_codec.hpp` | The text helpers of `dc_base` (`deckcast/base/text.hpp`) in `dc::fs::detail` |
| `src/checksum.hpp` | `crc32`, `crc16_ccitt` and `crc16_arc` as functions of one call, over the CRC classes of `dc_base` |
| `src/fat_layout.hpp` | `pack_fat_date` and `pack_fat_time`, with the FAT boot sector fields |

## FAT reader

`open_fat()` opens a FAT12, FAT16 or FAT32 volume, from the Microsoft FAT specification (FAT32 File System Specification, version 1.03). Floppy disk images, memory cards, USB drives and the partitions of hard disk images use it.

- The reader finds the FAT type from the count of clusters, as the specification tells: fewer than 4,085 clusters is FAT12, fewer than 65,525 is FAT16, and more is FAT32. The label and the OEM name in the BPB do not change the type.
- The root folder of FAT12 and FAT16 is a fixed area after the FATs. The root folder of FAT32 is a cluster chain that starts at the root cluster of the BPB.
- Long names come from the VFAT entries in UTF-16. The reader uses a long name only when the order numbers follow each other and the checksum agrees with the short name. Short names are code page 437 and become UTF-8. The Windows NT flags for a small base name and a small extension are used. A first byte of 0x05 is 0xE5.
- The label comes from the volume ID entry in the root folder, or else from the BPB.
- `FatVolume` gives the same `Entry` values as `IsoVolume`, with `list` (folders first), `find` (case is ignored for ASCII letters), `read`, `extents` and `walk`. `Entry::id` is the first cluster. As for HFS, `Extent::block` is a byte offset in the source. The hidden and system flags set `Entry::hidden`.
- An Atari ST floppy has the same BIOS parameter block as a PC floppy, but its boot sector starts with a 68000 branch (0x60) or with two zero bytes, and it has no 0x55AA signature. The reader takes such a boot sector when it gives 512-byte sectors and a floppy media byte (0xF0 or more).
- exFAT gives `unsupported`. NTFS and a sector that is not a FAT boot sector give `parse`.

The reader is safe on damaged volumes: a cluster chain that loops or goes out of the volume stops, a folder chain has a maximum length, and a file that is longer than its chain gives `parse`. The tests build a FAT12 floppy by hand, read a FAT32 volume of `write_fat32()`, and change bytes at random. CI makes FAT12, FAT16 and FAT32 volumes with `mkfs.fat` and copies a tree with long names to them with `mcopy` (both are black boxes). `tools/fat_check.py` compares `dc_disc_image fat-files` with the source tree.

## Greaseweazle floppy adapters

`greaseweazle.hpp` drives a Greaseweazle USB floppy adapter without the host tools of Greaseweazle. The command codes, the acknowledgement codes and the layouts of the results come from the public domain host tools (greaseweazle/usb.py, Keir Fraser). The user allowed them as the description of the protocol. The code is written for DeckCast and holds no code of the host tools.

- The board is a USB CDC ACM serial device with the USB ID 1209:4D69. `serial_port.hpp` opens it in raw mode: termios2 on Linux (any baud rate), termios and `IOSSIOSPEED` on macOS, and the Win32 communications functions on Windows. `list_greaseweazle_ports()` finds the boards by their USB ID (Linux sysfs, Windows SetupAPI). On macOS it gives the `/dev/cu.usbmodem*` ports.
- A command is the command byte, the length of the whole command and its arguments (little endian). The board answers with the command byte and an acknowledgement code, then the result. `Greaseweazle::open()` first sets 10000 baud and then 9600 baud, which clears the command state of the board. Then it reads the facts of the firmware: the version, the sample frequency and the model.
- `read_flux()` reads a track from index pulse to index pulse. The flux stream ends with 0. A byte from 1 to 249 is an interval. A byte from 250 to 254 starts a two-byte interval. The byte 255 starts an opcode with a 28-bit count: an index pulse or a space. `write_flux()` sends the same stream, with no-flux areas for long gaps and a dummy last interval, from the index pulse to the next one. A flux overflow or underflow is tried again.
- `flux_to_cells()` is a phase-locked loop. It follows the drive speed within ±10 % and turns the flux into MFM bit cells, which `decode_mfm_track()` of `hfe.hpp` decodes. `encode_mfm_track()` writes the IBM System/34 track layout that the data sheets of PC floppy controllers give: gap 4a, the index mark, gap 1, the ID and data fields with their CRCs, gap 3 and gap 4b.
- `track_geometry()` gives the bit cell width, the drive speed and the largest gap 3 (up to 84 bytes) that fits, for each format of `fat_image.hpp`. These are double density (2 µs) for up to 11 sectors, the 1.2 MB format at 360 rpm, high density (1 µs) for 18 to 21 sectors, and extra density (0.5 µs) for 36 sectors.
- `read_floppy()` reads each track side for two revolutions. It tries a track side again when sectors are missing or have a bad CRC. It gives the image with zeros for bad sectors and names them in the report, or it stops at the first one (`stop_on_error`). `write_floppy()` writes each track side and reads it back to verify it. A write-protected disk gives `io`. Both take the bus (IBM PC or Shugart), the drive unit, double steps for a 40-track disk in an 80-track drive, a progress function and a cancel flag. The motor is turned off at the end, also after an error.
- The geometry has an encoding (`TrackEncoding`): ISO/IBM MFM (the default) or Amiga MFM. `amiga_track_geometry()` gives an Amiga disk: 80 cylinders, 2 heads, and 11 sectors at 2 µs (880 KB) or 22 sectors at 1 µs (1.76 MB), from sector 0. With it, `read_floppy()` gives an ADF image and `write_floppy()` writes an ADF image, with the Amiga track encoding of `amiga_track.hpp`. The track number in the header of each Amiga sector must be cylinder × 2 + head; other sectors are "not found". `encode_track_side()` encodes one track side in the encoding of a geometry. The SCP and KryoFlux writers use it too, so an ADF image saves as Amiga flux. Inside, each encoding is a codec class (`TrackCodec`), so the drive loops are the same for all encodings.

The tests use an emulated board (`tests/greaseweazle_emulator.hpp`). It answers the commands, keeps the flux of each track side, gives reads that start in the middle of a revolution, and takes writes. The tests read and write 1.44 MB, 720 KB and 360 KB disks and Amiga disks (880 KB and 1.76 MB), with a flux overflow, a damaged sector, a write-protected disk, double steps and a cancel. No real board was used yet. `BM_GwTrackDecode` decodes a read of two revolutions of a 1.44 MB track, and `BM_MfmTrackEncode` encodes one.

## KryoFlux stream files

`kryoflux.hpp` reads and writes the stream files of a KryoFlux board. A dump of a disk has one file for each track side, named `trackCC.H.raw`. The layout comes from the public "KryoFlux Stream File Documentation" (Jean Louis-Guérin, revision 1.1). No KryoFlux software or firmware is used.

- `decode_kryoflux_stream()` reads the blocks of a stream: flux intervals of one, two and three bytes, overflow blocks, skip blocks, and out-of-band blocks. It checks the stream position of each StreamInfo and StreamEnd block, so that lost data gives an error. It reads the sample clock and the index clock from the KFInfo text ("sck=", "ick=") and uses the default clocks when the text does not give them. It puts each index pulse in place among the flux intervals, with the overflows before the pulse.
- `encode_kryoflux_stream()` writes flux as a stream file. It converts flux of another clock (for example a Greaseweazle read) to the KryoFlux sample clock.
- `read_kryoflux_dump()` reads all track files of the folder. It finds the density (2 µs, 1 µs or 0.5 µs cells) and the sectors on the first track. It puts each good sector in place by the cylinder of its ID, so a 40-track disk dumped with double steps gives a 40-track image. It reports the sectors that are bad or missing.
- `write_kryoflux_dump()` writes the flux of a disk as track files. `save_kryoflux_image()` encodes the sectors of an image as MFM tracks and writes them as a dump. `open_kryoflux_source()` gives the sectors of a dump as a block source.

This module does not drive a live KryoFlux board. It reads and writes the files of the KryoFlux software only.

The tests build streams block by block, encode and decode random flux with long intervals, and write and read dumps of double-density and high-density disks, with double steps and a missing track side. `BM_KryoFluxTrackDecode` decodes a stream file of two revolutions of a 1.44 MB track to its sectors.

## SCP flux images

`scp.hpp` reads and writes SCP files, which keep the flux of each track side of a floppy disk in one file. The SuperCard Pro, the Greaseweazle tools and other flux readers write them. The layout comes from the public "SuperCard Pro Image File Specification" (Jim Drew, version 2.5).

- The header has the signature "SCP", the version, the disk type, the revolutions of each track, the first and the last track, the flags, the heads, the resolution and a checksum (the 32-bit sum of the bytes from offset 10h). A table of 168 file offsets gives the tracks. Track n is cylinder n / 2 and head n mod 2.
- A track starts with "TRK" and its number. For each revolution it gives the time from index to index, the count of flux values and their offset. A flux value is 16 bits, big-endian, in ticks of 25 ns × (resolution + 1). A value of 0 adds 65536 ticks to the next value.
- `decode_scp()` gives the flux of each track with an index pulse at the start of each revolution. A bad checksum does not fail: `ScpImage::checksum_ok` is false. The optional footer gives the drive and the program that made the file.
- `encode_scp()` cuts the flux of each track at its index pulses and writes 25 ns ticks. It sets the index flag and the flag of a device other than the SuperCard Pro. A file of one head stores the tracks of side 0 (heads byte 1). An interval that is a multiple of 65536 ticks loses one tick (25 ns), because a value of 0 cannot end it.
- `read_scp_image()` finds the density and the MFM sectors, as `read_kryoflux_dump()` does: both use the same decoder. `save_scp_image()` encodes the sectors of an image as two revolutions of MFM flux for each side, with the PC disk type of its size. `open_scp_source()` gives the sectors of a file as a block source.

The tests build a file by hand with the overflow example of the specification, refuse cut and bad files, encode and decode long intervals, save and read disks of one and two heads, and read a footer. `BM_ScpTrackDecode` decodes an SCP file of two revolutions of a 1.44 MB track to its sectors.

## Flux sector maps

`flux_map.hpp` keeps the sector map of a flux read, as flux tools show it. `read_kryoflux_dump()` and `read_scp_image()` put it in `FloppyReport::flux`. `read_floppy()` of a Greaseweazle does the same from the last try of each track side; a sector that an earlier try read well is good on the map.

- For each track side, `FluxSideMap` gives the cylinder of the drive, the head, the rotation speed from the index pulses, the revolutions and a histogram of the flux intervals (bins of 0.1 µs). The peaks of a good MFM track are at 2, 3 and 4 cells.
- Each sector of a side is one `FluxSectorSpot`: its number, its angle from the index pulse (0 to 1 is one rotation), the part of the rotation that it uses, its reads over all revolutions, its good reads and its state. The state is good, bad data CRC, bad ID CRC or not found.
- The decoders give the cell of each sector on the track (`HfeSector::cell`, `AmigaSector::cell`). The angle is that cell divided by the cells of one rotation.
- A sector with a bad ID joins the sector at its angle. Else it is a spot of its own. A sector of the range that no read found gets an angle from the found sector with the nearest number, one sector pitch for each number between them. A side without sector IDs is unformatted, without spots.
- One template makes the map for ISO/IBM and Amiga sectors: each kind gives its facts through a small traits class.

The tests map a side by hand (reads over two revolutions, a bad ID on a good sector, a bad ID alone, a missing sector, a number out of the range) and map SCP images of PC and Amiga disks. `BM_FluxSideMap` maps one 1.44 MB track side of two revolutions.

## Atari ST floppy images

`msa.hpp` reads and writes MSA files (Magic Shadow Archiver), from the prose description of Damien Burke (ST-to-MSA 1.0, 1997). A plain ST image (`.st`) is the sectors in order, as an IMG file, and needs no decoder.

- The header is five big-endian words: the mark 0x0E0F, the sectors of a track, the sides minus one, and the first and last track (from 0).
- One block follows for each track and side, in the order track 0 side 0, track 0 side 1, track 1 side 0, and so on. A block starts with a big-endian word that gives its length.
- A block of a whole track (sectors × 512 bytes) is stored as it is. A shorter block is run-length encoded: 0xE5, the byte, and a big-endian word with the count make a run, and each other byte stands for itself. One 0xE5 byte is the run E5 E5 00 01.
- `decode_msa()` gives the image from track 0. The tracks before the first track of the file are zeros. A block that runs past the file, or a track that does not decode to a whole track, gives `parse`.
- `encode_msa()` writes all tracks of a plain image. As ST-to-MSA does, it encodes runs of 4 or more equal bytes and each run of 0xE5 bytes, and it keeps a track as it is when the encoding is not smaller.
- `floppy_geometry()` reads the sectors of a track and the sides from the boot sector (bytes 24 and 26). `is_atari_boot_sector()` finds an Atari boot sector. `atari_boot_executable()` tells if the 256 big-endian words of the boot sector add up to 0x1234, which makes TOS run it.

The tests encode the examples of the description (E5 AA 00 06 for six 0xAA bytes, and E5 E5 00 01 for one 0xE5), a track that does not get smaller, and a 720 KB image with an Atari boot sector, whose FAT volume then opens. `BM_MsaEncode` and `BM_MsaDecode` encode and decode a 720 KB image.

## CP/M disks

`cpm.hpp` reads the files of a CP/M 2.2 or CP/M 3 disk, from the prose description of the CP/M file system on seasip.info (John Elliott). No program source was read.

- A CP/M disk has no header that gives its layout. The layout is the disk parameter block (DPB) of the computer that wrote it. `cpm_formats()` gives the known layouts: the IBM 8-inch single density disk (77 tracks of 26 sectors of 128 bytes, 2 reserved tracks, 1 KB blocks, skew 6), the Amstrad CPC data and system formats, and the Amstrad PCW 180 KB, PCW 720 KB and PCW16 1.44 MB formats. `find_cpm_format()` finds a layout by its name (case is ignored).
- The directory starts at block 0, after the reserved tracks. An entry has 32 bytes: the user number (0 to 15; 0xE5 is a deleted entry), the name (8 bytes) and the type (3 bytes), the extent bytes EX and S2, the record count RC and the allocation map. The high bits of the type give the read-only, system and archive flags. Labels, date stamps and password entries are skipped.
- The allocation map has 16 block numbers of 8 bits when the disk has 256 blocks or fewer, and else 8 block numbers of 16 bits. One entry can hold more than one logical extent (16 KB): the extent mask (EXM) comes from the block size. The extent number is (32 × S2 + EX) / (EXM + 1), and the last entry of a file gives its length in 128-byte records.
- An extent that is missing (a sparse file) reads as zeros. CP/M 3 byte counts are not used: a file is a whole number of records.
- `CpmVolume` gives the same `Entry` values as `IsoVolume`, with `list`, `find`, `read`, `file_info` and `walk`. The files of user 0 are in the root. The files of each other user are in a folder "USER n". `file_info` gives the user, the flags and the records.
- `detect_cpm_format()` tries each layout of the size of the source and keeps the one whose directory has the most good entries and no bad ones.

The reader is safe on damaged disks: an entry with a block outside the disk, a bad name or a bad extent is left out, and the other files stay. The tests build Amstrad CPC, IBM 8-inch and PCW 720 KB disks by hand, with skewed sectors, files of more than one entry, 16-bit block numbers, a file part without storage and user folders, and they check that other disks give an error. `BM_CpmOpen` opens a PCW 720 KB disk with a full directory of 256 files and reads them.

`make_cpm_image()` makes a new CP/M image of a format from a list of `CpmNewFile` values, from the same notes.

- The image starts as E5h (a formatted disk). The reserved tracks hold no system, so the disk does not start the computer.
- A disk label makes a CP/M 3 label entry (user 20h) first. The files get blocks in order after the directory, and one directory entry for each 16 or 8 blocks. The last record of a file is filled with 1Ah (CTRL-Z).
- Names become capitals. A name has 1 to 8 characters and a type of 0 to 3. The characters `< > . , ; : = ? * [ ] /` and space are refused.
- The sector skew of the format applies to the directory and the data, as in the reader. `cpm_layout.hpp` holds the offset rule that the reader and the maker share.

The tests make an image of each known format and open it with `open_cpm()` and `detect_cpm_format()`. No CP/M tool is on the list of black-box validators.

## FAT floppy images

`make_floppy_image()` makes an empty FAT12 floppy image, and `FatImage` changes the files of a FAT12 or FAT16 image in memory. The layouts come from the Microsoft FAT specification (FAT32 File System Specification, version 1.03) and the BPB values of the standard IBM PC floppy formats.

- `floppy_formats()` gives 21 formats: the standard formats (160 KB, 180 KB, 320 KB, 360 KB, 720 KB, 1.2 MB, 1.44 MB and 2.88 MB), the two DMF formats of 1.68 MB (2 KiB and 1 KiB clusters), and the extra formats with more tracks or more sectors (200 KB, 205 KB, 400 KB, 410 KB, 800 KB, 820 KB, 1.48 MB, 1.6 MB, 1.64 MB, 1.68 MB and 1.72 MB). The extra formats and their FAT and cluster sizes come from the format table of the `dub-re-wimg` reference design. `find_floppy_format()` finds a format by its name, or the first format of an image size.
- A new image has a BPB with the extended signature, the label, the volume ID and the OEM name of `FloppyOptions`. Its boot code shows a "non-system disk" message, waits for a key and starts INT 18h.
- `add_file` writes a file with a long name (VFAT entries in UTF-16) when the name is not a valid short name. Short names get a unique `~n` tail. With `replace`, a file with the same name is replaced.
- `make_folder` makes a folder with "." and ".." entries. With `parents`, it makes the missing parent folders.
- `remove` deletes a file or a folder with all its contents: the entries get the 0xE5 mark and the clusters become free. `rename` gives a new name in the same folder and keeps the dates, the attributes and the data.
- `set_label` writes the label in the BPB and in the volume ID entry. `set_boot_sector` writes new boot code and keeps the BPB (bytes 3 to 61). The sector must end with 0x55 0xAA.
- Subfolders get one more cluster when they are full. The root folder has a fixed size: when it is full, `add_file` gives `io`. When too few free clusters are left, `add_file` gives `io`.
- `open` refuses FAT32 (`unsupported`), sectors that are not 512 bytes (`unsupported`) and images without a FAT boot sector (`parse`).

`dc_disc_image floppy-edit IMAGE SCRIPT` runs a script of tab-separated lines on an image: `new FORMAT LABEL` (a format name or a size in bytes), `add PATH FILE`, `mkdir PATH`, `rm PATH`, `mv PATH NAME` and `label TEXT`. CI runs `tools/floppy_edit_check.py`, which makes each floppy format and an image of `mkfs.fat`, changes them with a script, and checks the result with `fsck.fat` and with `mdir`, `mtype` and `mlabel` of mtools (black boxes). `BM_FatImageFill` measures the fill of a 1.44 MB image.

## Deleted files

The forensic scans of [disc-storage.md](../specs/disc-storage.md), section 6, give `RecoveredFile` values: the path, an `Entry` whose extents tell where the data is, the kind (deleted, lost or earlier session), the confidence (low, medium or high), and `name_guessed`. `read_recovered` reads the data through the extents. The scans do not write to the source.

`FatVolume::deleted` finds the deleted files and folders of a FAT12, FAT16 or FAT32 volume:

- It reads the deleted records of each live folder, and of each deleted folder whose first cluster is still free and starts with the "." record.
- A delete writes E5h over the first byte of each record. The long name records before a short record give the long name. The checksum of the short name gives the first letter back. Without long name records, "_" stands for the first letter, and `name_guessed` is true.
- The data of a file is its first cluster, then the next free clusters until the size is complete. The confidence is high when the clusters follow each other, and medium when the scan skips a used cluster.
- The scan drops a file whose first cluster is in use, a file without enough free clusters, and a file whose data is empty or one byte value only (`has_meaningful_data`).
- When the first bytes do not agree with the extension (`header_matches`, for example FF D8 FF for `.jpg`), the confidence is low.
- A deleted folder that fills its first cluster goes on in the next free cluster (in the next 4096 clusters) that looks like records and does not start another folder.

The tests delete files of the hand-made floppy: long and short names, a file that skips a used cluster, a deleted folder, and files that are written over, empty or have a wrong header. CI makes FAT12, FAT16 and FAT32 volumes with `mkfs.fat`, copies files with `mcopy` and deletes them with `mdel` and `mdeltree` (black boxes). `tools/fat_deleted_check.py` compares `dc_disc_image fat-deleted` with the deleted files.

`ExfatVolume::deleted` finds the deleted files and folders of an exFAT volume:

- A delete clears the InUse bit of each entry of an entry set, and the bits of its clusters in the allocation bitmap. The name and the stream stay, so the names are complete.
- The scan reads the deleted entry sets of each live folder, and each entry set of a deleted folder whose clusters are still free. A set counts when its checksum, with the InUse bits set again, is valid.
- A file without a FAT chain uses the clusters one after the other. The confidence is low when a live file uses some of them.
- A file with a FAT chain uses that chain when it is still complete and free (high). Otherwise it uses the first cluster and the next free clusters, as for FAT.
- A volume without an allocation bitmap uses the FAT: a cluster is free when its FAT entry is 0.

The tests make a volume with an allocation bitmap and each of these cases. CI writes files with the exFAT driver of the Linux kernel through a loop mount and deletes some of them: small files, a file in a FAT chain, and a folder with 40 files (black box). `tools/exfat_deleted_check.py` compares `dc_disc_image exfat-deleted` with the deleted files.

`NtfsVolume::deleted` finds the deleted files and folders of an NTFS volume:

- A delete clears the in-use flag of the MFT record and the bits of its clusters in `$Bitmap`. The record keeps the name, the parent folder and the runs.
- The scan reads each record that is not in use and is not an extension record.
- The path comes from the parent references: live folders, then deleted folders. "/?" stands for a parent that is not known any more.
- The data of a small file is in its record (`Entry::data`); the data of a larger file is in its runs (`Entry::extents`). The confidence is low when a live file uses some of its clusters.
- The scan drops a file whose first cluster is in use, a file without data or with data of one byte value only, and compressed, encrypted and sparse files. Names from the slack of the `$I30` indexes are not read yet.

The tests delete records of a volume of `write_ntfs()` by hand: a file in its record, a file in runs, a deleted folder with a file, and a file whose clusters are still in use. CI writes files with ntfs-3g and deletes some of them, with a folder (black box). `tools/ntfs_deleted_check.py` compares `dc_disc_image ntfs-deleted` with the deleted files.

### Lost files

`find_lost_files` searches byte ranges of a source for files by their headers (section 6.3 of the plan):

- The formats are JPEG, PNG, GIF, BMP, WAV, AVI, WebP, MP3 with an ID3 tag, MP4 and QuickTime, Ogg (Vorbis, Opus, Theora), FLAC, PDF, ZIP (with the Word, Excel, PowerPoint, OpenDocument, EPUB and JAR kinds) and 7z.
- The search looks for a header at each multiple of the alignment (512 bytes on disks, 2048 on discs).
- The ranges are one stream. Give the free space of a volume (`free_space` of `FatVolume`, `ExfatVolume` or `NtfsVolume`), and a file can go on across the used clusters between two free ranges. Give one range to search a whole source.
- The end of most files comes from their structure: the JPEG markers and the entropy-coded data, the PNG chunks, the GIF blocks, the RIFF size, the MP4 boxes, the MPEG audio frames, the Ogg pages, the ZIP central directory and the 7z start header. The confidence is high.
- FLAC and PDF have no length in their structure. A FLAC file ends at the next header or at a sector of zeros (low). A PDF file ends at its last "%%EOF" before that (medium).
- A JPEG file whose parts are around live clusters is not joined yet.

The tests build each format from its specification, put them at aligned offsets in random bytes, split one file around a used part, and search random data with damaged headers. CI makes files with Pillow (JPEG, progressive JPEG, PNG, GIF and BMP), the zipfile and wave modules of Python, and 7-Zip (black boxes). `tools/lost_check.py` checks that `dc_disc_image lost` finds them in a raw image and in the free clusters of a FAT volume after `mdel`.

### Earlier sessions

A multisession disc shows the file system of its last session. The data of the earlier sessions stays on the disc. `session_scan.hpp` finds it (section 6.2 of the plan):

- `find_session_volumes` finds the ISO 9660 volume of each session. The source gives the 2048-byte user data, where block N is sector N. The search tries the session starts of the TOC, then the start after each volume plus 11,400 blocks (lead-out, lead-in and pregap).
- With `SessionScanOptions::full_scan`, the search also reads each block for a primary volume descriptor. Use it when the TOC is damaged, or when a session is not at the usual gap.
- A volume counts only when its root folder is after its volume descriptors. Thus an ISO image that is a file of the disc is not a session.
- `earlier_session_files` compares each earlier volume with the last one. It gives the files that the last session does not show (deleted), and the files that it shows with other data (`RecoveredFile::replaced`). The kind is `earlier_session`, `RecoveredFile::session` gives the session, and the confidence is high.
- A file that more sessions keep with the same data is given once, from its newest earlier session.

The tests write three sessions with `IsoBuilder`: a file that a later session keeps, replaces or drops, a session that only the full scan finds, and an ISO image as a file. CI writes three sessions with `genisoimage -C` and `-M` (black box). `tools/session_check.py` compares `dc_disc_image sessions` with the files of the earlier sessions.

## exFAT reader

`open_exfat()` opens an exFAT volume, from the Microsoft "exFAT File System Specification" (2019). SDXC memory cards, USB drives and camera media use it.

- The reader checks the main boot sector: the name `EXFAT`, the 53 zero bytes where FAT keeps its BIOS parameter block, the sector and cluster shifts, the FAT and the cluster heap, the root cluster and revision 1.
- A folder has entry sets: a File entry, a Stream Extension entry and up to 17 File Name entries of 15 UTF-16 characters. The reader uses a set only when its checksum is valid. The label comes from the Volume Label entry of the root folder.
- A file or a folder with the NoFatChain flag has its clusters one after the other; other data follows the FAT chain. The bytes after the valid data length read as zeros.
- `ExfatVolume` gives the same `Entry` values as `IsoVolume`, with `list` (folders first), `find` (case is ignored for ASCII letters), `read` and `walk`. `Entry::id` is the first cluster. Dates have the offset from UTC when the volume keeps it. The hidden and system flags set `Entry::hidden`.

The reader is safe on damaged volumes: a FAT chain that loops stops, data that goes past the cluster heap gives `parse`, and an entry set with a bad checksum is left out. The tests build exFAT volumes from the specification (`tests/exfat_image.hpp`): a root folder in a chain of two clusters, a long name in four File Name entries, a valid data length that is shorter than the file, a folder of 200 files in a chain, a loop, and random changes. CI makes volumes with `mkfs.exfat` (clusters of 4 KiB and 32 KiB), writes a tree into them with the exFAT driver of the Linux kernel through a loop mount (both are black boxes), and compares `dc_disc_image exfat-files` with the tree (`tools/exfat_check.py`). Two large files are written in turns, so that the driver keeps them in FAT chains.

## FAT32 volumes

`write_fat32()` writes a new FAT32 volume with files and folders on a `RawDrive`, from the Microsoft FAT specification (FAT32 File System Specification, version 1.03). Dub uses it for a USB drive that boots with UEFI from `\EFI\BOOT`.

- `plan_fat32()` takes the cluster size of the Microsoft table: 512 bytes up to 260 MB, 4 KiB up to 8 GB, 8 KiB up to 16 GB, 16 KiB up to 32 GB and 32 KiB above. It takes a smaller cluster when the volume has fewer than 65,525 clusters, and a larger one when it has more than FAT32 allows. The data area starts at a whole cluster.
- The root folder is at cluster 2. The other folders follow, then the files in the order of the nodes. Each file has one run of clusters, so `Fat32Report` gives one byte offset for each file. A verify can read each file from the drive at that offset.
- A name that is a valid 8.3 name in upper case gets only a short entry. A name in lower case that is valid in upper case (`readme.txt`) keeps the short name `README.TXT` and gets long name entries. The other names get a short name with a `~N` tail and VFAT long name entries in UTF-16. Names are compared without case, as FAT does.
- The boot sector, FSInfo and their copies at sectors 6 and 7, both FATs, the folders and the files are written. The free clusters are not written.
- A file of 4 GiB or more is refused, because FAT32 cannot keep it.

`make_mbr()` makes the first sector of a drive with up to four partitions, the disk signature and the boot code. `no_bios_boot_code()` is the code of a drive that does not boot with BIOS: INT 18h, so the BIOS tries the next boot device. `clear_partition_tables()` writes zeros over the first and the last 64 KiB of a drive, so that no old GPT stays.

The tests read back the boot sector, FSInfo, the FAT chains, the long name entries and the data. The volumes were also checked with `fsck.fat`, `mtools` and 7-Zip as black-box validators.

### BIOS boot

With `Fat32Options::bios_boot`, the volume boots with BIOS and starts `\BOOTMGR`, the Windows boot manager. Use `bios_mbr_code()` as the MBR code, and set the boot flag of the partition. The boot code is our own: it is written from the FAT32 specification and the public description of how a loader starts BOOTMGR. The sources are `libs/fs/src/boot/mbr.asm` and `libs/fs/src/boot/fat32_vbr.asm`.

1. The MBR code moves itself to 0000:0600, reads the first sector of the active partition to 0000:7C00 and jumps to it. It uses INT 13h LBA reads, or CHS reads when the BIOS has no LBA functions.
2. The volume boot code puts the drive number in the BPB and reads its second part from sector 2 of the volume. A copy of sector 2 is at sector 8.
3. The second part finds `BOOTMGR` in the root folder, reads all of the file to 2000:0000 through the FAT, and jumps to it with DL = the drive number. The boot sector, with a correct BPB, stays at 0000:7C00, because BOOTMGR reads it.

The code needs a BIOS with INT 13h LBA functions and a 386 processor. It shows a short message and calls INT 18h when a step fails, for example when BOOTMGR is missing or does not fit in low memory.

After a change to a `.asm` file, run `tools/make_boot_code.py`. It assembles the files with NASM and writes `libs/fs/src/boot/boot_code.hpp`. CI makes sure that the header agrees with the sources.

CI checks the code in QEMU with `tools/bios_boot_check.py` and `dc_fat_image`:

- On Linux, the images start a test file in place of BOOTMGR, as an IDE disk and as a USB drive. The test file checks DL, the BPB at 0000:7C00 and the sum of its own bytes. The root folder has 40 long names before the file, and the 64 MiB image has 512-byte clusters, so the code reads many folder clusters and many FAT entries.
- On Windows, the images hold the BIOS BOOTMGR of the runner, without a BCD store. BOOTMGR must start and show its error screen about `\Boot\BCD`.

## NTFS volumes

`write_ntfs()` writes a new NTFS 3.1 volume with files and folders on a `RawDrive`. It uses the same `FatNode` list as `write_fat32()`, but a file can be 4 GiB or larger. Dub uses it for a USB drive with an ISO whose files FAT32 cannot keep. The writer was made from public documentation of the NTFS on-disk format. No NTFS source code was read.

- The clusters are 4 KiB (or the sector size, when it is larger). The MFT records are 1 KiB (or the sector size). The INDX blocks are 4 KiB.
- The clusters are used in this order: `$Boot`, `$MFT`, `$MFTMirr`, `$LogFile`, `$AttrDef`, `$Bitmap`, `$UpCase`, `$Secure:$SDS`, the MFT bitmap, the INDX blocks of the folders, then the files. Each file has one run of clusters, so `NtfsReport` gives one byte offset for each file. A small file is kept in its MFT record (offset 0), unless `NtfsOptions::small_files_in_records` is false; then each file that is not empty has clusters, so a verify can read each file at its offset.
- The system files are in records 0 to 11. `$Extend` has `$Quota` (24), `$ObjId` (25) and `$Reparse` (26), with empty indexes. The files and folders start at record 27.
- Each folder has a `$I30` index of `$FILE_NAME` keys in the order of `$UpCase`. A small index is in the record. A larger one is a B+ tree of INDX blocks, built from the leaves up, with `$INDEX_ALLOCATION` and `$BITMAP`.
- All files use one security descriptor (security id 256) in `$Secure`: the owner is Administrators, and Everyone and SYSTEM have full access. `$SDS` keeps it twice (at 0 and at 256 KiB), with its `$SDH` and `$SII` entries.
- `$LogFile` is filled with FFh. The system starts a new journal when it mounts the volume.
- `$UpCase` is the upper case table of Windows (`ntfs_upcase.hpp`). It started from the simple upper case mappings of Unicode 15.1, and the 244 values where Windows is different (for example U+00B5, Georgian and Cherokee) were changed to the Windows values that CI read with `RtlUpcaseUnicodeChar`. `chkdsk` reports a table that is different from its own table. Names are compared with it, so two names that differ only in case are refused. A name that is a valid 8.3 name when it is in upper case (for example `readme.txt` or `EFI`) uses the Win32 and DOS name space. Each other name uses the Win32 name space and gets a DOS 8.3 short name (for example `TR_SLO~1.TXT`) in a second `$FILE_NAME` attribute, because Windows `chkdsk` reports a long name without a short name as an error. Such a file has a link count of 2, and its folder index has an entry for each name.
- Windows file name rules apply: the characters `"*/:<>?\|` and control characters are refused. A name at the root that starts with `$` is refused, because the system files use these names.
- The boot sector is in sector 0 and its copy is in the last sector. The boot code is `no_bios_boot_code()`, or `NtfsOptions::boot_code`.

The tests read back the boot sector, the records (with the update sequence arrays), `$MFTMirr`, `$Volume`, `$UpCase`, the indexes (in order, through the B+ tree) and the data. The volumes were also checked with the `ntfs-3g` tools (`ntfsfix -n`, `ntfsls`, `ntfscat`) and 7-Zip as black-box validators. On Windows, CI runs `dc_ntfs_sample`: it writes a VHD with a volume of 2,000 files and a file of 4 GiB + 1 MiB, then Windows attaches the VHD, `chkdsk` checks the volume, and each file is compared with its copy. The step also compares `$UpCase` with the upper case table of Windows (`RtlUpcaseUnicodeChar`) and uploads that table as the `upcase-windows` artifact.

## NTFS reader

`open_ntfs()` opens an NTFS volume, from public documentation of the NTFS on-disk format and the LZNT1 algorithm of Microsoft "[MS-XCA] Xpress Compression Algorithm" (section 2.5). The hard disks of Windows computers and USB drives with large files use it. No NTFS source code was read.

- The reader checks the boot sector, then reads MFT record 0 at the cluster of the boot sector. The `$DATA` runs of record 0 give the place of each other record. A large MFT has more runs in extension records; the attribute list of record 0 names them.
- Each record and each INDX block must have its signature and a valid update sequence array. A stride whose last two bytes are not the update sequence number gives `parse`, because the write of the block did not end.
- A file with an attribute list gets the attributes of its extension records too. The parts of a non-resident attribute in more than one record become one list of runs.
- `list` goes through the `$I30` B+ tree from `$INDEX_ROOT` and the INDX blocks of `$INDEX_ALLOCATION`. It leaves out the DOS 8.3 names, and in the root folder the system files (records 0 to 15). The hidden and system flags set `Entry::hidden`. The size of a file comes from its `$DATA` attribute, because the size in the index can be old. Dates are UTC.
- `read` reads the unnamed `$DATA` stream: in the record, in runs, sparse (zeros), or compressed in units of 16 clusters with LZNT1. The bytes after the initialized size read as zeros. An encrypted (EFS) file gives `unsupported`. Other named streams and reparse points are not read; a junction shows as a folder.
- `Entry::id` is the MFT record number. `find` ignores the case of ASCII letters.

The reader is safe on damaged volumes: run lists that go outside the volume, attribute lengths that go outside a record, index entries that point outside the index and LZNT1 back references before the start of a chunk give `parse`. Index blocks that were seen already are not read again, so a loop in the tree stops. The tests read volumes of `write_ntfs()` (clusters of 512 and 4096 bytes, 600 files in one folder), expand LZNT1 data of a test compressor, read a compressed stream with a sparse and a stored unit, and change bytes at random. CI makes volumes with `mkntfs` (clusters of 512, 4096 and 65536 bytes, and one with compression) and copies 305 files into them with `ntfscp`, including a compressed text file of 2.2 MB (both are black boxes). `tools/ntfs_check.py` compares `dc_disc_image ntfs-files` with the source files.

## Split Windows images

`split_wim()` splits a Windows image (`install.wim`) into a spanned set of parts (`install.swm`, `install2.swm`, ...), so that a FAT32 drive can keep an image of 4 GiB or more. Windows Setup reads the parts in place of `install.wim`. Dub uses it for a Windows installation drive. The splitter was made from the Microsoft document "Windows Imaging File Format (WIM)".

- The function reads the header, the lookup table and the XML data of the image. It does not read the resources until a part is read, so the parts can go to `write_fat32()` as `FatReader` callbacks, without a temporary file.
- Part 1 has all the metadata resources. The file resources follow in the order of the lookup table. A new part starts when the next resource does not fit in `WimSplitOptions::max_part_bytes` (3800 MiB by default), with the header, the lookup table and the XML data of the part.
- Each part has a new header (the spanned flag, the GUID of the set, the part number and the count of parts), the resources as they are stored in the image, a lookup table of its own resources with its part number, and a copy of the XML data. The integrity table is not kept. Nothing is decompressed.
- These images are refused: an image that is already split, an image with solid resources (an `.esd` file), and an image with a resource that is larger than a part.

The tests split images that are made in memory and read back each part. A split of an image from DISM gave the same bytes as `DISM /Split-Image`, except the GUID of the set, and `wimlib-imagex verify` and `apply` accepted the parts as a black-box validator. On Windows, CI makes an image with DISM, splits it with `dc_wim_split`, and DISM applies both images from the parts; each file must have the hash of its source.

## Game discs

Most game consoles with discs use ISO 9660, and `open_iso9660` reads them. These readers are for the others. Each one derives from `RecordVolume` and reads all folders when it opens the disc.

| Reader | Discs | Notes |
| --- | --- | --- |
| `open_opera` | 3DO | The volume label is in block 0. A folder is a chain of 2048-byte blocks. An entry can have more than one copy (avatar) of its data; the reader uses the first |
| `open_xdvdfs` | Xbox, Xbox 360 | `find_xdvdfs` searches the start of the image and the three known places of the game partition (`kXdvdfsPartitions`). A folder is a binary tree of names. The reader does not use recursion, so a damaged tree cannot fill the stack |
| `open_nintendo_disc` | GameCube | The folder `sys` has the header, the apploader, the program and the file table. The folder `files` has the files of the game. It also reads the data of a decrypted Wii partition, whose offsets are in units of 4 bytes. A complete Wii disc gives `unsupported`: use `open_wii_disc` |

A damaged entry or folder is left out, and `info().damaged` is then true.

CI checks the XDVDFS reader against `xdvdfs`, and the GameCube and Wii readers against `wit`. These programs are black boxes. See `tools/game_disc_check.py`. No program was available to check the 3DO reader.

### Encrypted discs

Core has no keys and no function that finds a key. The user supplies them. `read_disc_keys()` reads a text file with one key of 32 hexadecimal digits in each line, or a file of 16 bytes. A line can start with a name and `=`, and `#` starts a comment. The keys stay in memory: no function writes a key to a file, a log or an error message. The decryption needs OpenSSL; without it, `disc_decryption_available()` is false.

The readers try each key and check the result, so the user does not have to tell what a key is for.

| Function | Keys | How the reader knows that a key is right |
| --- | --- | --- |
| `open_wii_disc` | The common key, or the title key of the partition | The hash of the first data block |
| `open_wii_u_disc` | The key of the disc and the common key | The signatures of the partition table and of the file tables. Blocks with hashes are also checked on each read |
| `open_ps3_disc` | The key of the disc | The first bytes of `EBOOT.BIN` |

- A Wii or Wii U disc opens as a `PartitionedVolume`: each partition is a folder. `locked()` gives the number of partitions that no key opens.
- `open_ps3_disc` changes the source of the disc, and `open_iso9660` then reads the files. Without the key, the names are visible, and a read of an encrypted sector gives `unsupported`. An image that is already decrypted opens without a key.
- The PlayStation 3 key must be the key that decrypts the sectors. The other form of the key in some files ("data 1") needs a second, fixed key, and core does not have it.

CI makes an encrypted Wii disc with `wit` and compares its files. The Wii U and PlayStation 3 readers were tested only with discs that the tests make.

### The console of a disc

`identify_console_disc(source, start, volume)` finds the console from the first two sectors of the data track, the ISO 9660 identifiers and the files of the volume. `ConsoleDiscInfo` gives the title, the product number, the version, the region, the maker, the date and the start program, when the disc has them.

The search is a table of detectors (`kDetectors` in `console_disc.cpp`). To add a system, write a function that fills a `ConsoleDiscInfo`, and add it to the table. The detectors of headers come before the detectors that read files.

| Found by | Systems |
| --- | --- |
| A header in the first sectors | Mega-CD, Mega-CD 32X, Saturn, Dreamcast, PC Engine, PC-FX, 3DO, GameCube, Wii, Wii U, Xbox, Xbox 360, FM Towns |
| A file | PlayStation, PlayStation 2, PlayStation 3, PSP, Neo Geo CD, CD32, CDTV, VIS |
| The ISO 9660 identifiers | Playdia, CDTV without its trademark file |
| The audio tracks (`identify_audio_disc`) | Jaguar CD |

LaserActive discs have the headers of a Mega-CD or a PC Engine disc, and FM Towns Marty discs are FM Towns discs. The function cannot tell them apart.

### Tracks as files

The discs of the PC Engine, the PC-FX and the Jaguar have no file system. The programs on them find their data by the sector number. `TrackVolume` shows one file for each track, and one for the start program when the boot sector gives its place:

| Track | File |
| --- | --- |
| Audio | A WAV file |
| Mode 1 | An ISO file with 2048 bytes for each sector |
| Mode 2, and the program tracks of a Jaguar disc | A file of raw 2352-byte sectors |

## Disc images

`deckcast/fs/disc_image.hpp` is one model of a CD in image files, for all image containers. A reader of a container gives a `DiscImage`: a `DiscLayout` (sessions, tracks with mode, control bits, pregap, indexes and ISRC, the catalogue number and CD-TEXT) and `ImageExtent` entries that tell where the sectors and the sub-channel are in the files.

- `DiscImage::read_raw()` gives raw 2352-byte sectors. A sector stored with 2048 or 2336 bytes gets its sync, header, EDC and parity. A pregap that the files do not hold is made: zeros for audio, an empty sector for data.
- `DiscImage::read_subchannel()` gives 96 bytes of packed sub-channel (P to W). When the image has no sub-channel, P and Q come from the layout (`make_q_subchannel()`).
- `DiscImage::track_source()` gives the 2048-byte user data of a data track as a `BlockSource`, so the ISO 9660 and UDF readers can read a track of any image.
- `open_disc_image()` selects the reader from the extension and the first bytes (`detect_image_format()`).

| Container | Read | Write |
| --- | --- | --- |
| ISO (2048-byte sectors) | `open_iso_image()` | |
| CUE sheet with BIN files (`REM SESSION` for more sessions, `PREGAP`, `MOTOROLA`, `CDG`) | `open_cue_image()` | `write_bin_cue()` |
| CloneCD (CCD, IMG, SUB) | `open_clonecd()` | `write_clonecd()` |
| Roxio Toast (`.toast`) and Apple CD/DVD master (`.cdr`): 2048-byte sectors | `open_iso_image()` | `write_user_data_image()` |
| Apple disk image (UDIF `.dmg`, `.sparseimage`, `.sparsebundle`, Disk Copy 4.2 `.image`) | `open_dmg()`, `open_dmg_source()` | `write_dmg()`, `write_diskcopy42()` |
| Alcohol 120% (MDS version 1, MDF) | `open_alcohol()` | `write_alcohol()` |
| Nero (`.nrg`, versions 1 and 2) | `open_nero()` | `write_nero()` |
| DiscJuggler (`.cdi`, versions 2, 3 and 3.5) | `open_discjuggler()` | `write_discjuggler()` |
| GDI (`.gdi` and its track files) | `open_gdi_image()` | |
| Raw sectors (`.tao`, `.dao`, `.raw`, `.2352`, `.2448`, `.bin` or `.img` without a CUE or CCD file) | `open_raw_image()` | |
| Scrambled CD dump (`.scram` and `.scrap` of redumper, `.scm` of DiscImageCreator): see [Scrambled CD dumps](#scrambled-cd-dumps) | `open_scrambled_image()` | |
| BlindWrite 5 and 6 (`.b5t`, `.b5i`, `.b6t`, `.b6i`) | `open_blindwrite()` | |
| WinOnCD (`.c2d`) | `open_winoncd()` | |
| Pinnacle InstantCopy (`.pdi`), Global Image (`.gi`), Easy CD Creator (`.cif`), Virtual CD (`.vc4`, `.fcd`), Gear (`.p01`), PlexTools (`.pxi`), Prassi (`.gcd`), Rimage (`.rmg`): from the sectors, estimated | `open_scanned_image()` | |
| EnCase forensic image (`.E01`, `.Ex01`, `.s01`): see [Forensic images](#forensic-images-e01-ex01-l01) | `open_ewf()`, `EwfImage::open()` | `write_ewf()` |
| IsoBuster managed image (`.ibp` and `.ibq`) and debug dump (`.ibdat` and `.ibadr`): see [IsoBuster images](#isobuster-images) | `open_ibp()`, `open_ib_dump()` | `write_ibp()`, `write_ib_dump()` |

A DMG file (`deckcast/fs/dmg.hpp`) has a data fork of chunks, an XML property list with one `mish` table for each partition in the `blkx` array, and a 512-byte `koly` trailer. The tables list chunks of 512-byte sectors: zeros, free space, raw data, ADC, zlib, bzip2, LZFSE or LZMA. `open_dmg_source()` gives the sectors as a `BlockSource` (512-byte blocks) and expands one chunk at a time; `open_dmg()` gives them as one Mode 1 track.

The reader also opens these kinds. The layouts come from public format descriptions (the Keramics format notes and the Disk Copy 4.2 notes of the 68kMLA wiki). CI on macOS checks them against hdiutil as a black box.

- Segmented images: the first file (`NAME.dmg`) and `NAME.002.dmgpart` and after. The trailer gives the segment count. The data forks of the segments make one data stream, and a chunk can go on in the next segment.
- Older UDIF images keep the tables in a resource fork, not in an XML property list. The fork is in the file (a flattened image), in an AppleDouble file `._NAME` (entry 2), or in the named fork of macOS.
- Sparse images (`sprs` at byte 0): a 4096-byte header with the sectors of a band, the media sectors and the band number of each band slot in the file. A band that the image does not hold is zeros.
- Sparse bundles: a folder with `Info.plist` (`band-size` and `size`) and a `bands` folder with one file for each band, named in hexadecimal. A missing or short band file gives zeros.
- Disk Copy 4.2 images: an 84-byte header (the name, the data size, the tag size, two checksums, the encoding, the format byte and the magic word 0100h), then the data, then the tags. The reader gives the data.
- Encrypted images: a version 1 container (a 1276-byte `cdsaencr` footer) or a version 2 container (an `encrcdsa` header with key protectors). The password key protector has PBKDF2-HMAC-SHA1 with a salt and an iteration count, and the key encryption key unwraps the AES key and the HMAC key with AES-192-CBC or 3DES-CBC (version 1 with 3DES as RFC 3217 does). Each data block (512 or 4096 bytes) is AES-128 or AES-256 in CBC mode; its IV is the first 16 bytes of HMAC-SHA1(HMAC key, block number). Inside the container there is a UDIF image, a sparse image or raw sectors. An encrypted sparse bundle has the container header in its `token` file, and the bands hold the encrypted blocks.

`DmgOpenOptions::password` gives the password. An encrypted image without a password, or with a wrong password, gives `invalid_argument`. `dmg_needs_password()` tells if a file or a bundle is encrypted. `open_disc_image()` takes `ImageOpenOptions::password`, and `image_needs_password()` tells if an image needs it. The crypto comes from OpenSSL; `dmg_encryption_available()` tells if the build has it. A build without OpenSSL gives `unsupported` for encrypted images.

With `DmgOptions::password`, `write_dmg()` writes the image, then encrypts it as a version 2 container: random AES and HMAC keys, an AES-192 key protector with a PBKDF2 key of the password (hdiutil refuses a 3DES key protector), and 512-byte blocks. `DmgOptions::key_bits` is 128 or 256. `write_diskcopy42()` writes a Disk Copy 4.2 image with the data checksum and without tags. NDIF images (Disk Copy 6) are not read: no public description of their table was found. `write_dmg()` writes one table with chunks of 1 MiB: raw (UDRO), zlib (UDZO), bzip2 (UDBZ), LZFSE (ULFO) or LZMA (ULMO), a zero chunk for zeros, and CRC-32 checksums of the data fork, the table and the image. A chunk that the compression does not make smaller is stored raw.

The compressions use libraries: zlib, bzip2, liblzma (XZ Utils) and LZFSE. On macOS, LZFSE comes from the compression library of the system. `dmg_compression_available()` tells which compressions the build has. A chunk of a compression that the build does not have gives `unsupported`. An LZMA chunk is an xz stream; the reader also reads the older `.lzma` form.

`write_bin_cue()` (`deckcast/fs/bin_cue.hpp`) writes one BIN file of raw 2352-byte sectors and a CUE sheet. The BIN file holds each track from its pregap, one track after the other. It does not hold the gaps between sessions. The CUE sheet keeps the flags, the ISRCs, the indexes, the catalogue number and the session numbers. It does not keep the sub-channel or the CD-TEXT.

A CloneCD image has a CCD file (INI text with the full TOC: points A0h, A1h, A2h, the tracks, and B0h between sessions), an IMG file of raw sectors, and a SUB file with the packed sub-channel of each sector. The IMG file holds the sessions one after the other, from LBA 0. It does not hold the sectors between a lead-out and the next session, or the first 150 sectors of the pregap of the first track of a later session. `INDEX 0` in `[TRACK n]` gives the first stored sector of the track. Each track after track 1 has it, also when it is the same as `INDEX 1`. This is how libmirage reads CloneCD images. `open_clonecd()` also reads an IMG file that holds all sectors from LBA 0 to the last lead-out. `write_clonecd()` writes the files under temporary names first.

An Alcohol image (`deckcast/fs/alcohol.hpp`) has an MDS file and an MDF file. The MDS file starts with "MEDIA DESCRIPTOR" and has session blocks, TOC entry blocks (A0h, A1h, A2h and one for each track), an extra block for each track (the pregap and the length) and the name of the data file ("*.mdf" means the MDS name with `.mdf`). The MDF file holds the sectors of each track from its pregap, one track after the other. The pregap of track 1 (150 sectors before LBA 0) is not stored. The start offset of a track entry is the place of index 1 in the MDF file, and the stored pregap is just before it (libmirage agrees). `write_alcohol()` writes raw 2352-byte sectors, or 2448-byte sectors with the raw P to W sub-channel when the image has a sub-channel. The MDS file does not hold the catalogue number, ISRC, index 2 and higher, or CD-TEXT. An MDS version 2 file (Daemon Tools MDX) gives `unsupported`. The DPM block (offset 54h of the header: a count, the offset of each block, and for each block its number, start sector, resolution, entry count and entries) becomes `DiscImage::dpm()`; `write_alcohol()` writes the DPM data of the image as one block. The layout is written from public notes about the format. CI checks it with libmirage (see below), because no prose specification is available.

`open_disc_image()` also reads a DPM file next to an image of any format (the image name with `.dpm`, see [cd-dpm.md](cd-dpm.md)) when the image has no DPM data of its own.

A Nero image (`deckcast/fs/nero.hpp`) holds the sectors first, then big-endian chunks, then a footer: "NER5" and a 64-bit offset of the first chunk (version 2), or "NERO" and a 32-bit offset (version 1). Each session has a CUEX chunk (CUES in version 1) with the sector address of each index, and a DAOX chunk (DAOI) with the catalogue number and, for each track, the ISRC, the sector size, the mode and the file offsets of index 0, index 1 and the end. ETN2 and ETNF chunks list track-at-once tracks, SINF chunks give the tracks of each session, and CDTX holds the CD-TEXT packs. `write_nero()` writes version 2 with raw 2352-byte sectors, or 2448-byte sectors with the raw sub-channel. It stores the 150 sectors before LBA 0 as the pregap of track 1. Unlike an MDS file, a Nero image keeps the indexes, the ISRCs, the catalogue number and the CD-TEXT. The layout is written from public notes about the format, and CI checks it with libmirage.

A DiscJuggler image (`deckcast/fs/discjuggler.hpp`) holds the sectors of the tracks from byte 0, each track with its stored pregap in front of it. A little-endian descriptor follows, then an 8-byte trailer: the version (2, 3 or 3.5) and the position of the descriptor (from the start of the file in versions 2 and 3, from the end in version 3.5). The descriptor gives the sessions and a record for each track: two start marks, a file name, the pregap, the length, the mode (audio, Mode 1 or Mode 2), the start sector, the stored sectors and the sector size (2048, 2336, 2352, or 2448 with the raw sub-channel). Three flag fields add optional blocks to a record, and the reader skips them. A session without tracks is an open session. The reader places track 1 so that its index 1 is LBA 0. It takes the start sector of each other track when it leaves room for the pregap; otherwise the track follows the previous track by its stored pregap. The stored pregap of the first track of a later session also holds the gap of the session (the lead-out and the lead-in, 11250 sectors); the reader does not make these sectors part of the track. `write_discjuggler()` writes version 3.5 with raw 2352-byte sectors. It stores the 150 sectors before LBA 0 as the pregap of track 1, and the gap of each later session as empty sectors in the pregap of its first track. A DiscJuggler image does not keep the indexes after index 1, the ISRCs, the catalogue number or CD-TEXT. The layout is written from a clean-room description of the format: one person read an open-source extractor and wrote the description, and the code was written only from the description. CI checks the files with libmirage. libmirage reads more than the extractor: the writer also sets the 78-byte block at the end of each record (its flag is FFFFFFFF), puts 12 bytes after the last record of the last session and 13 bytes after the other sessions, and adds a disc block after the last session. The disc block is a session with no tracks, the two start marks, the track count, the file name, the lead-out, the medium type, an empty volume ID, the MCN fields and the CD-TEXT length. These parts were found with black-box tests of libmirage (only its parser messages were used, not its source code). The reader skips them.

### GDI, raw sectors and containers read from their sectors

`deckcast/fs/raw_image.hpp` reads images that have no descriptor, and containers whose descriptor is not published. The rules come from ECMA-130 and from public descriptions of the GDI text format. Nobody examined the code of another reader.

- **GDI.** Line 1 gives the number of tracks. Each other line gives the track number, the start LBA, the type (0 audio, 4 data), the sector size (2352 or 2048), the file name (in quotes when it has spaces) and a field that is not used. A track from LBA 45000 is in the high-density area of the GD-ROM, which is session 2. A gap between two tracks of one session becomes the pregap of the second track. When a track file is longer than the gap to the next track, its last sectors are not used. The mode of a data track of 2352-byte sectors comes from the header of its first sector.
- **Raw sectors.** A sync at byte 0 and a header one sector later at byte 2448 select 2448-byte sectors (the 96 bytes of the sub-channel after each sector). Else the sectors are 2352 bytes. A file of 2448-byte sectors without a sync at byte 0 is found from its size (a multiple of 2448 but not of 2352) or from the `.2448` extension. When the sub-channel has usable Q channels (ADR 1, correct CRC) for at least half of the sectors, the tracks, index 0, index 1, the later indexes and the control bits come from them. The sub-channel can be packed or raw: the format that gives more usable Q channels in the first 64 sectors is used. Without a sub-channel, the sync and the header of each sector divide the file into runs: a run of data sectors with consecutive header times and one mode is a data track, and the other sectors are audio tracks.
- **Containers read from their sectors.** The scan finds the first sector with a sync and a valid header in the first 64 MiB of the data file (the `.b5i` or `.b6i` file for BlindWrite, else the file itself). The header of the next sector, 2448 or 2352 bytes later, gives the sector size. Then all the sectors are divided into runs, as for raw sectors. The other sectors before the first data run are the descriptor, and so is a run of other sectors at the end with fewer than 300 sectors (4 seconds). A run of other sectors between two data runs with fewer than 300 sectors is the pregap of the next track. A jump of the header times of more than 300 sectors starts a new session. When the scan finds no raw sector, it looks for an ISO 9660 (`\1CD001\1`) or UDF (`\0BEA01\1`) volume descriptor in the first 64 MiB, at sector 16 of a run of 2048-byte sectors. The ISO 9660 volume space size gives the number of sectors. These layouts have `DiscLayout::estimated` set. The scan does not find an audio track before the first data track, an audio-only disc, or a container whose data is compressed (they give `parse`).

### Scrambled CD dumps

`deckcast/fs/scrambled_image.hpp` reads the dumps of programs that read all sectors of a CD as audio. The data sectors still have the scrambler of ECMA-130 (see [cd-yellow.md](../books/cd-yellow.md#5-scrambler)). The write offset of the disc moves the data, so a sector does not start at a multiple of 2352 bytes. The facts come from the public documentation of the programs (`dub/clean-room/scram-format.md` in the project files). Nobody examined the code of another program, and no real dump was tested yet.

| File | Program | Companions with the same name |
| --- | --- | --- |
| `.scram`: from LBA -45150 | redumper | `.fulltoc`, `.toc`, `.subcode` |
| `.scrap`: as `.scram`, with data sectors that the drive descrambled | redumper | `.fulltoc`, `.toc`, `.subcode` |
| `.scm`: without the lead-in | DiscImageCreator | `.ccd`, `.sub` |

- **Tracks.** The first usable file of `.fulltoc`, `.ccd` and `.toc` gives the sessions and the tracks. A `.toc` file does not tell the sessions, so all tracks are in session 1. The Q channel gives the pregaps and the indexes from index 2.
- **Write offset.** In each session, the reader searches for two data sectors in sequence. Their headers give the byte of LBA 0. A session without a data track uses the offset of the session before it. A disc without a data track uses an offset of 0.
- **Sub-channel.** The reader searches for two records in sequence with a correct Q channel. Their times give the record of LBA 0, and they tell if the format is raw or packed.
- **Descramble.** `DiscImage::read_raw()` descrambles a sector of a data track that has the sync, or whose scrambled header has the correct time. It gives the stored bytes of other sectors, for example zeros for a sector that was not read.
- **Without a TOC.** The Q channel gives the layout up to the first lead-out. Without a sub-channel, the headers give it, as for raw sectors, and `DiscLayout::estimated` is set.

The reader does not use the `.state` file, so it does not report samples with read errors. It does not read the CD-TEXT, the ISRCs or the catalogue number of a redumper dump.

`BM_ScrambleCdSector` measures the scrambler (about 34 GiB/s in a release build). `BM_ScrambledImage` measures the open of a dump of 20 000 sectors without a TOC (about 4 ms), and the open and the read of all its sectors (about 26 ms).

### BlindWrite and WinOnCD

`deckcast/fs/disc_containers.hpp` reads the descriptors of BlindWrite 5 and 6 and of WinOnCD. The layouts come from a clean-room format description (`dub/clean-room/disc-containers-format.md` in the project files). A separate session wrote that description from a study of another program, with no code in it. The readers were written from the description and its test vectors only. The description says that its BlindWrite model was not checked against real files. The vectors are in `libs/fs/tests/disc_containers`.

- **BlindWrite.** The descriptor starts with `BWT5 STREAM SIGN`. The reader searches the descriptor for data blocks: a 52-byte fixed part (the byte length at +4, the file offset at +24, the first LBA at +40, the sector count at +44, the name length at +48), then the name of the data file (UTF-16LE with the length in characters, ASCII, or UTF-16LE with the length in bytes; only the last path part is used, without case), then 4 bytes. The byte length divided by the sector count gives the sector size. When the block does not state it, the first of 2352, 2448, 2048 and 2336 that fits the data file is used. Then the reader searches for the sessions in order: a 16-byte header (the number, the number of entries, the first and the end LBA, the first and the last track) and 64-byte (or 72-byte) entry records. A track record gives the type at +0 (1 audio, 2 and 6 Mode 1, 3 to 5 Mode 2), the sub-channel flag at +8, the pregap at +22, the LBA of index 1 at +42, the length at +46 and the session at +58. Each track must be in one data block. The stored pregap is the smallest of the pregap, the sectors of the block before the track, and the LBA of the track. With 2448-byte sectors and the flag, the last 96 bytes of each sector are the raw sub-channel. A data file (`.b6i`, `.b5i`, also `name-01.b6i`) opens through the descriptor of the same name.
- **WinOnCD.** The file starts with `Adaptec CeQuadrat VirtualCD File` or `Roxio Image File Format`. The number of track blocks is at byte 36 (u16) and the table offset at byte 42 (u32). Each 44-byte block is one index of one track: the first and the last LBA (+4, +8), the file offset (+12, u64), the sector size (+20), the session (+37), the track (+38), the index (+39), the mode (+40: 0 audio, 1 Mode 1, others Mode 2) and a compression flag (+41). The index 1 block gives the start, the mode and the sector size. The blocks from index 1 give the length and the later indexes. An index 0 block whose data ends where the index 1 data starts is the stored pregap. Compressed data gives `unsupported`.
- When the signature or the tables are not usable, both readers use `open_scanned_image()`, and the layout is estimated.

`BM_OpenBlindWrite` measures the open of the BlindWrite vector with two sessions (about 0.1 ms in a debug build).

`BM_FindCdSync` measures the search for the first sector in 8 MiB without a sync (the worst case, about 12 GiB/s in a debug build). `BM_ClassifyRawSectors` measures the check of the headers of 4096 sectors of 2352 and 2448 bytes. `BM_OpenScannedImage` measures the open of a container of 20 000 sectors (about 45 MiB), with the full scan.

The tests open a CUE sheet with a stored pregap, an index 2 and a `PREGAP`, write it as a CloneCD image and open that again: the layout, each sector and the Q sub-channel must be the same. They also keep two sessions through a CloneCD image and open a CCD file with CD-TEXT and hexadecimal fields. On Linux, CI writes an ISO file as a CloneCD image and as DMG files (raw, zlib, bzip2 and LZFSE) with `dc_disc_image`. `ccd2iso` and 7-Zip (`7z t` and `7z x`) must give the same ISO file back. 7-Zip 23.01 does not read LZMA chunks, so only the unit tests check them. The DMG tests write and read each compression, and refuse damaged bzip2, LZFSE and LZMA chunks. The DMG tests also read a hand-made DMG file with two tables, ADC, zero, free and raw chunks. The Alcohol and Nero tests write the CUE disc as an MDS file and as an NRG file, keep the DPM file of the CUE disc as the DPM block of the MDS file, write a CloneCD image with its sub-channel with 2448-byte sectors, keep two sessions and refuse damaged files. The NRG file must give all of the CUE layout back.

On Linux, CI also builds libmirage (CDemu) and uses it only as a black box. `tools/mirage_check.c` reads an image through the public libmirage API, and `tools/disc_image_check.py` writes an ISO file, a mixed-mode CUE disc and a CUE disc with two sessions as Alcohol, Nero and CloneCD images. For each image, `dc_disc_image tracks` of the source, `dc_disc_image tracks` of the image and `mirage_check` must give the same tracks: the start, the end and a hash of the user data of each track.

`BM_CloneCdWrite`, `BM_AlcoholWrite` and `BM_NeroWrite` measure the write of a 16 MiB ISO file as a CloneCD image (about 185 MiB/s), an Alcohol image and a Nero image (each about 200 MiB/s).

### IsoBuster images

`deckcast/fs/isobuster.hpp` reads and writes the two kinds of IsoBuster image. The layouts come from the format description of the IsoBuster reference (`IBP_IBQ_FORMAT.md` in `dub-re-buster`). No code of IsoBuster or of the reference was read. No file that IsoBuster made was compared with the description yet, and CI has no IsoBuster to check the files.

- **Managed image.** The `.ibp` file has a plain prefix of 58h bytes (the signature `IBP file`, the version, the checksum and the key bytes), a header block of E8h bytes XORed with a key byte, one track record of 100 bytes for each track (bytes 1 to 62h XORed with byte 0), the CD-TEXT (a READ TOC format 5 response), the sector bitmap (a set bit is a missing sector) and a bitmap index entry. The `.ibq` file holds sector k (LBA k) at byte k × the block size, with no header. It can be split: `name.ibq`, `name.ibq01`, `name.ibq02`, ... (or `name01.ibq`, ...).
- `read_ibp()` gives the header, the track records and the counts of missing sectors: `unreadable` below the scan range, `not_read` at or after the scan range or after the end of the IBQ file. The checksum of the header block must agree (a CRC-32 table used shifting left from the seed 22Bh, `ibp_checksum()`).
- `open_ibp()` makes the tracks from the records. A data track gets its mode from the mode code, else from the header of its first sector. The gap after the track before in the same session becomes the pregap; the first track of a later session gets a pregap of 150 sectors. A version 5 file stores the first track from LBA 0 with its real start at 34h; the reader moves it back. A missing sector reads as zeros. A block device (a hard disk or a flash drive) opens as one Mode 1 track of 2048-byte sectors. A managed clone (version 4) without an IBQ file gives `not_found` with the device id of its destination drive.
- `write_ibp()` writes 2048-byte sectors when all tracks are Mode 1, else raw 2352-byte sectors, from LBA 0 to the end of the disc. The sectors of each track from its pregap are stored; the other sectors (the lead-out and the lead-in between sessions) are marked missing. It writes version 2 (version 5 when the first track starts after LBA 0), sub-version 5, the key bytes that IsoBuster writes, and the CD-TEXT. Indexes after index 1, ISRCs and the catalogue number are not kept. `IbpWriteOptions::part_bytes` splits the IBQ file.
- **Debug dump.** The `.ibdat` file has a header of 30h bytes (the signature, the version, the block size, the raw block size, the device type and the blocks of the medium), then the blocks. The `.ibadr` file has the LBA of each block (64 bits in version 2, 32 bits in version 1). `open_ib_dump()` gives one track: Mode 1 user data for blocks of 512, 1024, 2048 or 4096 bytes, Mode 2 for 2336 bytes, and the mode of the first sector for 2352 bytes. A block that the dump does not hold reads as zeros; when an LBA is stored twice, the first block wins. `write_ib_dump()` writes the user data of the first data track.
- `open_disc_image()` and `detect_image_format()` know the formats as `ImageFormat::isobuster` and `ImageFormat::isobuster_dump`, also from the signatures of a file without the extension. `dc_disc_image convert IMAGE OUT.ibp` and `OUT.ibdat` write them.

The tests write a CD with a data track, an audio track and two sessions, check the prefix and the checksum, and open it again: the tracks, the pregaps and the sectors must be the same. They split an ISO file into parts of 1 MiB, open an IBP file made from the description without the writer (version 5, key byte 27h, a mode from the sector headers, CD-TEXT, a missing range, a scan range and a short IBQ file), open a block device and a managed clone, refuse damaged files, and write and open debug dumps of 2048, 512 and 2352-byte blocks.

`BM_IbpWriteRead` measures the write of a 16 MiB ISO file as an IBP image and the read of all its sectors (about 100 MiB/s; the encode of the raw sectors takes most of the time). `BM_IbqSparseRead` reads the image with every second sector missing (about 200 MiB/s).

## Compressed ISOs and virtual disks

`deckcast/fs/packed_image.hpp` reads and writes ISO files in a compressed container. `deckcast/fs/virtual_disk.hpp` reads and writes virtual hard disks. Both give a `BlockSource` of the bytes of the image (`open_packed_source()` and `open_virtual_disk()`). `open_packed_image()` and `open_virtual_disk_image()` give a `DiscImage` with one track: a raw CD track of the mode of the first sector when the bytes are raw 2352-byte sectors, else a Mode 1 track of 2048-byte sectors. `open_disc_image()` opens all of these formats. It finds them by their signature, so the extension can be different.

| Format | Read | Write |
| --- | --- | --- |
| CISO (`.cso`), version 1 (deflate) and version 2 (deflate and LZ4) | Yes | Yes |
| ZISO (`.zso`): LZ4 blocks | Yes | Yes |
| JSO (`.jso`): LZO1X or zlib blocks | Yes | No |
| DAX (`.dax`): zlib frames of 8 KiB, versions 0, 1 and 2, with the areas that are not compressed | Yes | Yes (version 1, or 2 from 4 GiB) |
| UltraISO (`.isz`): zlib, bzip2, zero and stored chunks, segment files `.i01` and up | Yes | No |
| gzip (`.gz`), with more than one member | Yes | Yes |
| bzip2 (`.bz2`), with more than one stream | Yes | Yes |
| ZIP (`.zip`, ZIP64): stored, deflate and bzip2 entries | Yes | Yes |
| GCZ (`.gcz`), WBFS (`.wbfs`, with its parts) and the CISO of Nintendo discs (`.ciso`): GameCube and Wii | Yes | No |
| WIA (`.wia`) and RVZ (`.rvz`): GameCube and Wii | Yes | No |
| WUX (`.wux`): Wii U | Yes | No |
| CHD (`.chd`), version 5: CD, GD-ROM, DVD and hard disk | Yes | No |
| VHD (`.vhd`): fixed, dynamic and differencing | Yes | Yes (fixed and dynamic) |
| VHDX (`.vhdx`): fixed, dynamic and differencing, with the log replayed | Yes | Yes (fixed and dynamic) |
| VMDK (`.vmdk`): monolithic and split sparse, stream-optimized, flat and delta | Yes | Yes (sparse, stream-optimized and flat) |
| VDI (`.vdi`): fixed, dynamic and differencing | Yes | Yes (fixed and dynamic) |
| QCOW (`.qcow`) version 1, and QCOW2 (`.qcow2`) versions 2 and 3 with compressed clusters, extended L2 entries and a backing file | Yes | Yes (QCOW2 version 3, with or without compression) |

Read rules:

- The block formats (CSO, ZSO, JSO, DAX and ISZ) read the index at the start and expand one block for each read. The reader keeps the last block.
- WIA and RVZ keep the partitions of a Wii disc without the hashes and the encryption. The reader makes both again, 2 MiB at a time, so the source has the same bytes as the disc. It needs OpenSSL for this.
- A CHD file has hunks of deflate, LZMA, Zstandard, Huffman or FLAC data (`flac_frame.hpp` decodes the frames). The reader checks the CRC of each hunk. `open_disc_image()` gives a CD or a GD-ROM with all its tracks, and makes the parity again that the file leaves out. A file that needs its parent file, a LaserDisc and a version before 5 give `unsupported`. The sub-channel of the file is not used.
- The gzip reader makes an access point each 8 MiB on the first pass. A read after that starts at the nearest access point. The first open reads the full file one time to get the size.
- The bzip2 reader finds each block by its 48-bit signature. It expands the blocks on all processor cores on the first open, to get the size of each block. After that, a read expands only the blocks that it needs.
- The ZIP reader selects the entry with an image extension. If there is none, it selects the largest entry. An encrypted entry gives `unsupported`.
- A differencing disk opens its parent from the name in the file (VHD, VHDX, VMDK and QCOW2) or from the UUID in the same folder (VDI). A chain can have 16 parents. A missing parent gives `not_found`.
- Encrypted disks, QCOW2 clusters compressed with zstd and QCOW2 external data files give `unsupported`.

Write rules:

- `write_packed_image()` and `write_virtual_disk()` write to `<file>.part` and rename the file at the end. A failure or a cancel removes the temporary file.
- A block that is all zeros is not stored in the virtual disks. CSO and DAX store a block as plain data when the compressed block is not smaller. CSO version 2 keeps the smaller of deflate and LZ4.
- JSO, ISZ, CHD and the formats of Nintendo discs are read only: a write gives `invalid_argument`.

The unit tests write each format and read it back, read hand-made JSO, ISZ, differencing VHD and VHDX log files, and refuse damaged files. On Linux, CI runs `tools/image_pack_check.py` with `dc_image_pack` as a black-box check. `qemu-img` must read the VHD, VHDX, VMDK, VDI and QCOW2 files that `dc_image_pack` writes, and `dc_image_pack` must read the files that `qemu-img` writes, including a QCOW2 overlay and a VMDK delta. gzip, bzip2, pbzip2, unzip and 7-Zip check the gzip, bzip2 and ZIP files in the same way. The CSO, ZSO, JSO, DAX and ISZ layouts come from public format descriptions. `maxcso` checks CSO and ZSO when it is on the PATH.

`tools/game_disc_check.py` reads GCZ, WBFS, CISO and WIA files of `wit`, and CHD files of `chdman` with each codec. No program was available to make RVZ and WUX files, so only the unit tests check them.

## Archives

`deckcast/fs/archive.hpp` lists the files of an archive and reads them. `open_archive()` finds the format from the first bytes of the file, so the extension can be different. An `Archive` gives all entries in the order of the archive (`entries()`). It adds an entry for each folder that holds files but has no entry of its own. `read()` reads bytes of a file from a byte offset.

| Format | Reader |
| --- | --- |
| ZIP (also `.jar` and `.apk`), with ZipCrypto and AES encryption | libarchive |
| 7z | libarchive |
| RAR 1.5 to 4, and RAR 5 | libarchive |
| TAR, CPIO, AR (and Debian packages), RPM, WARC and ISO 9660 | libarchive |
| Microsoft Cabinet (`.cab`), LHA and LZH, XAR (`.pkg`, `.xip`) | libarchive |
| One compressed file: gzip, bzip2, xz, lzma, lzip, compress (`.Z`), zstd and LZ4, with or without TAR in it | libarchive |
| MacBinary I, II and III (`.bin`, `.macbin`) | dc_fs |
| BinHex 4.0 (`.hqx`, RFC 1741) | dc_fs |
| AppleSingle and AppleDouble (RFC 1740) | dc_fs |
| Compound File Binary ([MS-CFB]): Windows Installer packages (`.msi`, `.msm`, `.msp`), Office 97 to 2003 documents and other OLE files | dc_fs |
| SquashFS 4.0 images (`.squashfs`, `.sqfs`, `.sfs`, `.snap`) with gzip, LZMA, LZO, xz, LZ4 or zstd | dc_fs |
| Compiled HTML Help (`.chm`, `.chi`, `.chq`, `.chw`, the ITSF format), uncompressed or LZX compressed | dc_fs |
| ARJ (`.arj`, and self-extracting ARJ programs) with methods 0 to 4 | dc_fs |
| StuffIt 1.5 to 4 and StuffIt 5 and later (`.sit`, `.sea`), alone or in a MacBinary or BinHex file (`.sit.bin`, `.sit.hqx`) | dc_fs |

Rules:

- The reader uses only the decoders inside libarchive. It never starts an outside program.
- A Macintosh file has a data fork and a resource fork. `read()` with `ArchiveFork::resource` reads the resource fork. `ArchiveEntry` gives the Finder type, creator and flags. A "/" in a Macintosh name becomes ":".
- A read that comes after the previous read of the same file continues the decoding. A read before it starts the decoding again from the start of the archive. Thus a sequential read is fast, also in a solid 7z or RAR archive.
- An encrypted file with no password or a wrong password (`ArchiveOptions::password`) gives `invalid_argument`.
- A hard link (TAR, CPIO) reads the data of the file that it names. A symbolic link gives its target in `ArchiveEntry::link`.
- `clean_archive_path()` removes "/" at the start, empty parts and "." parts. A ".." part stays. The caller must not write outside its folder.
- `ArchiveOptions::max_entries` limits the entries, and `ArchiveOptions::max_memory_bytes` limits a decoded BinHex file. The reader keeps a BinHex file in memory, because the format has no index.
- A compound file shows each storage as a folder and each stream as a file. Windows Installer packs the names of its streams into the UTF-16 units 0x3800 to 0x4840. The reader unpacks them, so that the names are the table names ("!File", "!_StringData") and the names of the cabinets ("data.cab"). A control character in a name shows as "[N]", for example "[5]SummaryInformation". The format is `msi` when a name is packed, else `cfb`. A cabinet in a package opens as a CAB archive when the caller extracts it.
- A StuffIt archive opens as the archive, also when it is the data fork of a MacBinary or BinHex file. The reader expands compression methods 0 (none), 1 (RLE90), 2 (LZW), 3 (Huffman), 13 (LZSS and Huffman) and 15 (Arsenic). Methods 5 and 8 have no public description, and encrypted files cannot be read. These give `unsupported` when the caller reads the file. The reader checks the CRC of each header and each fork, and gives `parse` when a CRC is wrong. The reader keeps the last expanded fork in memory, to a limit of `ArchiveOptions::max_memory_bytes`. The format is `stuffit` for the old format and `stuffit5` for StuffIt 5 and later.
- A SquashFS image shows its folders, files, symbolic links and special files (devices, named pipes and sockets, as empty files with their type in `ArchiveEntry::mode`). `ArchiveInfo::filters` gives the compressor. The reader reads the blocks of a file on demand and keeps the last block, so a random read of a large file is fast. A block of size 0 reads as zeros (a sparse file). The zstd blocks need libzstd, and the LZMA and xz blocks need liblzma; without the library, a read gives `unsupported`. Hard links show as separate files, and extended attributes are not read.
- A CHM file shows the files and folders of its directory. The system files with names that start with "::" are not shown; the files that start with "#" or "$" (for example "#SYSTEM") are shown. `ArchiveInfo::filters` gives "LZX" when files are in the compressed section. The reader decodes the compressed section frame by frame (32 KiB) and keeps the frames of the last reset interval. A read starts the decoder at the reset point before the data, so a random read of a large file is fast. A sequential read goes on from one reset interval into the next.
- An ARJ archive shows its files and folders. Volume labels and chapter labels are not shown. A name of an MS-DOS, OS/2 or Windows host uses "\\" between the parts; the reader changes it to "/". A name is UTF-8 when it is valid UTF-8, else code page 437 (or code page 1252 when the archive has the ANSI flag). A UNIX host gives the POSIX time and mode; the other hosts give the MS-DOS date and time. The reader expands a compressed file into memory (to a limit of `ArchiveOptions::max_memory_bytes`), keeps the last file, and checks its CRC-32; a wrong CRC gives `parse`. An encrypted (garbled) file and a file that goes on in another volume give `unsupported`. A self-extracting archive opens when it has the "aRJsfX" string of the MS-DOS and Windows modules, or when its name ends in ".arj".
- A build without libarchive opens only the Macintosh formats, StuffIt archives, compound files, SquashFS images, CHM files and ARJ archives. The other formats give `unsupported`.

The MacBinary, BinHex, AppleSingle and AppleDouble readers come from the public format descriptions. The compound file reader comes from the Microsoft Open Specification [MS-CFB]. It reads versions 3 and 4 (sectors of 512 bytes and 4 KiB), the DIFAT chain, the mini stream and the directory tree, and refuses loops in chains and in the tree with `parse`. The unit tests write archives of each format with libarchive and read them back, also backward and forward in one file. They read hand-made MacBinary, BinHex, AppleSingle, AppleDouble and compound files, and refuse damaged files and wrong passwords. On Linux, CI makes Windows Installer packages with `wixl` (msitools, a black box), extracts their streams with 7-Zip, and compares them with `dc_disc_image archive-files`, and the embedded cabinet with the source files (`tools/msi_check.py`).

The SquashFS reader comes from the public format description "Squashfs Binary Format" of the squashfs-tools-ng project. No reader source code was used. It refuses a folder that is inside itself, listings that are cut off, and blocks outside the image with `parse`. The unit tests write images with a small test writer (`tests/squashfs_writer.hpp`: LZ4 and stored blocks, fragments, a sparse file, a link and a folder of 600 files) and read them back, and read damaged images without a crash. On Linux, CI makes images of one source tree with `mksquashfs` (squashfs-tools, a black box) for each compressor and for other settings (block sizes of 4 KiB and 1 MiB, no fragments, fragments for all files, no compression), and compares `dc_disc_image archive-files` with the tree (`tools/squashfs_check.py`).

The CHM reader comes from the public description "Microsoft's HTML Help (.chm) format" of Matthew T. Russotto and the "Unofficial (Preliminary) HTML Help Specification" pages. The LZX decoder (`src/lzx.cpp`) comes from the Microsoft Open Specification [MS-PATCH], without the chunk size prefix and the extra length field that only LZX DELTA has. No reader or decoder source code was used. At each reset point, the decoder clears the code lengths, sets the repeated offsets to 1 and reads the E8 header again. The E8 positions count from the reset point. When a match points before the reset point where the decoder started, the reader decodes again from the start of the section. The reader refuses directories and reset tables outside the file, trees with too many codes, and data that ends early with `parse`. The unit tests write CHM files with a small test writer (`tests/chm_writer.hpp`: verbatim, aligned offset and uncompressed blocks, repeated offsets, E8 translation, each window size, 300 files in more than one directory chunk) and read them back, also from the end to the start, and read damaged files without a crash. On Linux, CI compiles HTML Help projects with `chmcmd` (Free Pascal, a black box), extracts them with 7-Zip, and compares `dc_disc_image archive-files` with 7-Zip and with the sources (`tools/chm_check.py`).

The ARJ reader comes from "ARJ TECHNICAL INFORMATION" (TECHNOTE.TXT, September 2001) of ARJ Software for the headers. Methods 1 to 3 use the LZH static Huffman block format; the decoder (`src/lzh.cpp`) comes from the "Compression Algorithm Specification" of the UEFI specification (chapter 19), which describes the same format with 14 position symbols. ARJ uses 17 position symbols, a 5-bit size field for them and a window of 26624 bytes. Method 4 has no public description. Its format came from the output of the `arj` program for chosen inputs (a black box): each token starts with a unary count; a count of 0 is a literal byte, else the count gives the string length, and a second unary count gives the distance. No ARJ, LHA or UEFI decoder source code was used. The unit tests write archives with a small test writer (`tests/arj_writer.hpp`: stored files, methods 1 and 4, a folder, an MS-DOS name, an encrypted file, a self-extracting archive) and read them back, and read damaged archives without a crash. On Linux, CI makes archives of one source tree with `arj` (ARJ 3.10 for Linux, a black box) for each method, with the maximum compression option and as a self-extracting program, and compares `dc_disc_image archive-files` with the tree (`tools/arj_check.py`).

The StuffIt reader comes from the public format write-ups of the XADMaster project wiki ("StuffItFormat", "StuffIt5Format", "Rle90Algorithm", "CompressAlgorithm", "StuffItAlgorithm3", "StuffItAlgorithm13" and "StuffItArsenicAlgorithm"). No decoder source code was used. The write-ups give the CRC-16 polynomial as 0x1021, but the CRC values of real archives agree only with polynomial 0x8005, low bit first (the "ARC" CRC-16). The reader uses that CRC. The header CRC of a StuffIt 5 entry is over the header with the CRC field set to zero. The unit tests write archives of both formats with a small test writer (`tests/stuffit_writer.hpp`, methods 0, 1, 3 and 13 with each predefined code set) and read them back alone, in MacBinary and in BinHex. They refuse damaged headers and forks, and read random compressed data of each method without a crash. On Linux, CI downloads pinned freeware archives from the Info-Mac mirror (by SHA-256, kept only in the CI cache) and reads each fork in full (`tools/stuffit_check.py`). Each fork has a CRC, so this checks methods 0, 2, 3, 13 and 15 against data that StuffIt itself wrote. CI also extracts the archives with `unar` (The Unarchiver, a black box) and compares the sizes and hashes of the data forks and resource forks. unar 1.10 does not open the two MacBinary files of the odd kinds and crashes on one other archive, so these three are not compared.

## Forensic images (E01, Ex01, L01)

`deckcast/fs/ewf.hpp` reads and writes the Expert Witness Compression Format (EWF) of EnCase and other acquisition programs. An image is a set of segment files (`.E01`, `.E02`, ..., `.E99`, `.EAA`, ...). Each file starts with a signature and holds sections. The media data is kept in chunks of 32 KiB (64 sectors of 512 bytes, by default). Each chunk is zlib data or the data with an Adler-32 checksum. The image also keeps the case facts and the MD5 and SHA-1 digests that the acquisition program calculated.

| Kind | Extension | Read | Write |
| --- | --- | --- | --- |
| EWF version 1, sectors (EnCase 1 to 7, FTK Imager, linen, ewfacquire; also SMART `.s01`) | `.E01` | `EwfImage::open()`, `open_ewf()` | `write_ewf()` (EnCase 6 layout) |
| EWF version 2, sectors (EnCase 7 and later) | `.Ex01` | `EwfImage::open()`, `open_ewf()` | `write_ewf()` with `version = 2` |
| Logical evidence, version 1 (EnCase 5 to 7) | `.L01` | `LogicalEvidence::open()` | `write_logical()` |
| Logical evidence, version 2 | `.Lx01` | `LogicalEvidence::open()` | |

- `EwfImage` is a `BlockSource` of the sectors of the media. It also reads the media data as bytes (`read_media()`), and one chunk at a time (`read_chunk()`). A cache keeps the last chunk. A chunk with a bad checksum or bad zlib data gives `parse`. A missing segment file gives `not_found`. An encrypted EWF2 image and bzip2 chunks give `unsupported`.
- `open_ewf()` gives an image of sectors as one Mode 1 track of 2048-byte sectors, as `open_dmg()` does. `open_disc_image()` and `detect_image_format()` know the format as `ImageFormat::ewf`. Thus the image browser, the converter and the burner of a program accept an E01 file of a CD or DVD.
- `verify_ewf()` reads each chunk, checks its checksum, and calculates the MD5 and SHA-1 of the media data. Then it compares them with the stored digests (the `hash`, `digest` and `xhash` sections of version 1; the MD5 and SHA-1 sections of version 2).
- `write_ewf()` writes a `BlockSource` or the first data track of a `DiscImage`. Version 1 writes the EnCase 6 layout: two `header2` sections (UTF-16), a `header` section, `volume`, groups of `sectors`, `table` and `table2` (16 375 chunks at most in one table), `data`, `error2`, `digest`, `hash` and `done`. Version 2 writes the device information, the case data, the sector data and sector tables (chunks aligned to 16 bytes), the error table, the MD5 and SHA-1 sections and `done`. A full segment file ends with `next`, and the next file starts. The writer stores a chunk as it is (with its Adler-32) when zlib does not make it smaller. The files are written under temporary names and renamed at the end.
- `LogicalEvidence` reads the entry list of an L01 file (the `ltree` section: UTF-16 text with the categories `rec`, `perm`, `srce`, `sub` and `entry`) or of an Lx01 file (the single files section). The tags of each entry are found from the tag line, so the order of EnCase 5, 6 and 7 is read. The data of a file comes from the media data through its binary extents (`be`), its duplicate data offset (`du`), or one byte that fills the file (the sparse flag). `verify_logical()` compares the MD5 of each file with its stored MD5, and checks all chunks and the digests of the media data.
- `write_logical()` writes files and folders (from `logical_sources()` of a folder on the disk) as an L01 file: the data of the files one after the other in the chunks, and one entry for each file and folder with its size, its modification time, its MD5 and its extent.

The format is written from the public description of the format by Joachim Metz (the "Expert Witness Compression Format (EWF)" and "EWF2" documents of the libyal project, GNU FDL). No code of another implementation was read. The description does not explain all fields. These parts come from black-box tests with libewf (see below):

- The previous section offset of a version 2 section descriptor is the offset of the descriptor of the previous section. The reader also accepts a previous section that ends where the next one starts.
- The entry of a version 2 sector table gives the offset in the segment file and the stored bytes, with the 4 bytes of the Adler-32 of a chunk that is not compressed.
- The root of the `perm` category of an L01 entry list needs the permission type `10`: libewf refuses an empty type.

The writer does not write EWF2 encryption, bzip2 chunks, Lx01 files, the session section of optical discs, or EnCase 7 `ltypes` and `map` sections. An L01 image of EnCase that keeps a block size other than 512 bytes in its volume section was not tested.

The tests write images of each version and compression with chunks of 32 KiB to 128 KiB, and read them back: the sectors, the case facts, the read errors and the digests. They also split an image into segment files of 1 MiB, find a damaged chunk, refuse a missing segment and a short file, read a hand-made image of the original SMART layout (chunks in the table section), write and read L01 files, and read a hand-made L01 entry list in the EnCase 7 order with a file in two extents, a sparse file and a duplicate file.

On Linux, CI checks the formats with libewf as a black box (`tools/ewf_check.py`): the `ewf-tools` package (ewfacquire, ewfverify) and the `pyewf` module of the `libewf-python` package. ewfacquire writes E01 images (no, fast and best compression, many segment files, an optical disc with 2048-byte sectors), and `dc_ewf export` must give back the source. `dc_ewf write` writes E01 and Ex01 images; ewfverify must accept the E01 images, and pyewf must read the same data and case number from each image. `dc_ewf logical` writes a folder tree as an L01 file, and pyewf must list the same files with the same data and MD5.

`BM_EwfWrite` measures the write of 16 MiB as an E01 and an Ex01 image with fast compression (the MD5, the SHA-1, zlib level 1 and the file writes). `BM_EwfRead` reads all sectors of the image, and `BM_EwfVerify` checks it with `verify_ewf()`. In a Release build on a 4-core Linux computer, the write gives about 85 MiB/s, the read about 2.2 GiB/s and the check about 140 MiB/s. MD5 and SHA-1 take most of the time of the write and of the check.

## Raw CD sectors

`cd_sector.hpp` makes raw 2352-byte sectors as ECMA-130 gives them.

- `encode_mode1_sector` and `encode_mode2_form1_sector` write the sync, the address of the logical sector (in BCD, sector + 150), the XA subheader (Mode 2), the user data, the EDC and the P and Q parity.
- `cd_edc` is the 32-bit EDC. It reads eight bytes at a time with eight slices of the table (about four times faster than one byte at a time; `BM_CdEdc`). `put_cd_parity` writes the Reed-Solomon product code over GF(2^8). A Mode 2 sector takes the header as zero for the parity.
- `encode_mode2_form2_sector` writes a sector with 2324 user bytes and an EDC, but no parity. MPEG streams on a CD and the empty sectors of a gap use it.
- `bcd_address` and `frames_of` change between a number of frames and the minute, second and frame in BCD that the tables of a disc hold.
- `check_cd_sector` tells if the EDC and the parity of a Mode 1 or Mode 2 Form 1 sector are correct. For a Mode 2 Form 2 sector it checks the EDC. An EDC of 0 is also correct, because a writer can leave it out.
- `Mode2Form1Sink` is a `BlockSink` of 2048-byte blocks on a sink of 2352-byte blocks. It writes each block as a Mode 2 Form 1 sector. A block in `record_ends` gets the submode 0x89 (end of record, data, end of file). Other blocks get 0x08 (data). Use it with `IsoBuilder` to make a BIN file for a CUE sheet with "MODE2/2352".

The tests encode each sector of the clean-room Photo CD disc image again and compare it byte for byte.

The reader gives back each field that the builder writes. The tests build volumes and read them with `open_iso9660`.

## SACD images

`read_sacd(source)` reads an SACD disc image (Scarlet Book) without encryption. The image can have 2048, 2054 or 2064 bytes in each stored sector. The reader finds the size from the place of the master TOC.

- `SacdDisc` holds the master TOC: the version, the album set, the catalogue numbers, the genres, the date, the language and the album and disc text. It also holds the stereo area and the multi-channel area, when the disc has them.
- `SacdArea` holds the area TOC: the frame format (plain DSD 3 in 14, 3 in 16, or DST), the channels, the play time, the audio sectors, the area text, the tracks and the entries of the access list.
- `SacdTrack` holds the start and the length in frames (1/75 s), the start sector, the index points, the ISRC, the genre and the track text.
- `read_sacd_frames(source, disc, area, first, count)` gives the audio frames from frame `first`. It selects the frames by the time codes in the audio sectors. The start sector of a track and the access list of a DST area are only seek hints.
- `read_sacd_track(source, disc, area, track)` gives a track as `formats::DsdAudio`, which `formats::write_dsf` and `formats::write_dsdiff` can write. A DST-coded frame gives `ErrorCode::unsupported`: read the frames with `read_sacd_frames` and decode them with `dsp::DstDecoder`. A missing frame becomes DSD silence.
- Text in the Latin character sets becomes UTF-8. Other character sets are given back without a change.

The reader takes versions 1 and 2 of the format. For a version 2 disc, it reads the area TOCs for older players, so it does not show bonus tracks. It finds the lists of the area TOC by their names, because some programs do not use the order of the format.

The reader is written from the documents of the format, not from the code of other readers. The tests build images with `tests/sacd_image.hpp`. The reader also gives the same bytes as an independent test image of the clean-room work (the SHA-256 of each channel).

## Photo CD

A Kodak Photo CD is a CD-ROM XA disc with an ISO 9660 volume. `PHOTO_CD/INFO.PCD` holds the disc facts, `PHOTO_CD/OVERVIEW.PCD` holds a thumbnail of each picture, and `PHOTO_CD/IMAGES/IMGnnnn.PCD` holds one Image Pac for each picture.

- `RawSectorSource` reads a raw disc image (a BIN file with 2352-byte sectors) as 2048-byte blocks. It takes the user data of Mode 1 and Mode 2 Form 1 sectors. Use it between a `FileSource` with 2352-byte blocks and `open_iso9660`.
- `find_photo_cd(volume)` finds the folders and files. The names match without regard to case. It reads INFO.PCD when it can. `read_iso_file` reads a whole file into memory.
- `read_image_pac_info(pac)` reads the facts of an Image Pac: the highest level, the rotation code, the 4Base and 16Base sectors, the scan dates and the scanner.
- `decode_image_pac(pac, level)` gives the PhotoYCC planes of one level. Base/16, Base/4 and Base are plain bytes. 4Base and 16Base are Huffman-coded differences to the interpolated lower level. A damaged coded row does not fail: it keeps the interpolated lower level, and `bad_rows` counts it. A file with ADPCM audio or without the level gives `ErrorCode::unsupported`.
- `pcd_to_rgb(planes, color)` gives 8-bit RGB at the luma size. `PcdColor::kodak` is Kodak's display formula. `PcdColor::srgb` is linear Rec. 709 RGB, clipped at 1.0, with the sRGB curve. `rotate_rgb(picture, code)` turns the picture for display.
- `parse_info_pcd` gives the serial number, the dates and the start sector of each picture. `parse_overview_pcd` gives the rotation of each thumbnail, and `overview_thumbnail` gives one thumbnail at Base/16.

The reader does not read 64Base (Image Pac extensions of Pro Photo CD) or the ADPCM audio of Portfolio discs.

The reader is written from a clean-room description of the format, not from the code of other readers. The tests use the clean-room vectors in `libs/fs/tests/photo_cd` (gzip files): two Image Pacs, INFO.PCD, OVERVIEW.PCD and a raw disc image. They compare the SHA-256 of each plane at each level, and of the RGB pictures, with the values of the vectors. The tests of the vectors need zlib; a build without zlib skips them.

## Photo CD writer

`photo_cd_writer.hpp` makes the files of a new Photo CD. Existing Photo CD players and readers can read these files.

- `make_pcd_pyramid(planes)` makes all levels from the PhotoYCC planes of the highest level. The highest level can be Base, 4Base or 16Base. Each lower level is the rounded mean of 2 x 2 pixels.
- `encode_image_pac(pyramid, options)` makes one Image Pac. It writes the plain levels, the Huffman tables, the sector pointers and the coded rows of 4Base and 16Base. The default tables are the Kodak tables (`pcd_kodak_tables`). `check_pcd_table` makes sure that a table is a full prefix code.
- `fit_pcd_picture(upright, level)` fits an RGB picture to the size of a level. It keeps the aspect ratio and adds black bars. It stores a portrait picture turned on its side and sets the rotation code to 1. `resize_rgb` changes the size of an RGB picture.
- `rgb_to_ycc(picture, color)` changes RGB to PhotoYCC. It is the inverse of `pcd_to_rgb`. `make_image_pac` does all of these steps for one picture.
- `make_info_pcd` makes INFO.PCD from the serial number, the dates and the start sector of each picture. `make_overview_pcd` makes OVERVIEW.PCD from the Image Pacs.
- `write_photo_cd_disc(images, options, raw)` writes a full single-session Photo CD as raw Mode 2 Form 1 sectors. The volume is an ISO 9660 level 1 CD-ROM XA volume with PHOTO_CD/INFO.PCD, PHOTO_CD/OVERVIEW.PCD, PHOTO_CD/IMAGES/IMGnnnn.PCD and a CDI folder. The writer plans the volume first, to put the sector of each Image Pac into INFO.PCD. Each Image Pac comes from a `FileReader`, so the pictures do not have to be in memory together.
- `PhotoCdDiscOptions::cdi_files` puts files in the CDI folder, after the Image Pacs. `PhotoCdDiscOptions::application` sets the application identifier of the volume. A CD-i player starts the program at that path, for example `CDI/CDI_DCPC.APP`. Without a program, the CDI folder is empty and a CD-i player cannot show the disc.
- Do not put the CD-i programs of Philips or Kodak on a disc. Use an original program, for example the viewer of DeckCast Dub.
- Computers and Photo CD readers can read the disc. Burn the BIN file as a CD-ROM XA disc.

The writer does not make 64Base, ADPCM audio or multisession discs. The tests make the Image Pacs, INFO.PCD, OVERVIEW.PCD and the whole disc image of the clean-room vectors again and compare them byte for byte.

## Benchmarks

`dc_fs_bench` has these benchmarks:

- `BM_IsoWalk`: open a volume with 1600 files in 40 folders and walk it.
- `BM_IsoWalkRockRidge`: open a Rock Ridge volume and list a folder of 2000 files with NM, PX and TF entries.
- `BM_OperaOpenWalk`, `BM_XdvdfsOpenWalk` and `BM_NintendoOpenWalk`: open a 3DO, Xbox or GameCube disc with 2000 files in 20 folders and walk it.
- `BM_WiiPartitionRead`: read a file of 32 MiB from an encrypted Wii partition in parts of 64 KiB.
- `BM_WiiGroupRebuild`: make the hashes and the encryption of 2 MiB of a Wii disc, as the WIA and RVZ reader does.
- `BM_ChdRead`: read a CHD file of 16 MiB with deflate hunks.
- `BM_FlacFrames`: decode 64 FLAC frames of 4096 stereo samples.
- `BM_IdentifyOtherDisc`: look for the console of a disc that is not for a console.
- `BM_TrackVolumeRead`: read an audio track of 32 MB as a WAV file in parts of 64 KiB.
- `BM_HfsOpenWalk`: open an HFS volume with 2000 files in 20 folders and walk it.
- `BM_HfsPlusOpenWalk`: open an HFS+ volume with 2000 files in 20 folders (4 KiB catalog nodes) and walk it.
- `BM_HfsPlusRead`: read a file of 8 MiB with 16384 extents, most in the extents overflow file, in parts of 64 KiB.
- `BM_Apple2ProdosRead`: open a ProDOS disk in DOS order and read a file of 100 blocks through the sector interleave.
- `BM_AmigaOpenRead`: open an FFS disk with 20 files of 40 KiB in 4 folders and read all files.
- `BM_AmigaTrackDecode`: decode the MFM cells of one double-density Amiga track to its 11 sectors.
- `BM_D64OpenRead`: open a full Commodore 1541 disk image and read its one file of 664 sectors through the sector chain in parts of 64 KiB.
- `BM_EnsoniqRead`: open an Ensoniq disk and read a file of 1500 blocks, each in a different place, through the FAT in parts of 64 KiB.
- `BM_EmuE4Read`: open an E-mu E4 volume with 1 MiB clusters and read a bank of 8 MiB whose clusters are in reverse order, in parts of 64 KiB.
- `BM_GwTrackDecode` and `BM_MfmTrackEncode`: decode a Greaseweazle read of two revolutions of a 1.44 MB track to its sectors, and encode a 1.44 MB track as MFM cells and flux.
- `BM_KryoFluxTrackDecode`: decodes a KryoFlux stream file of two revolutions of a 1.44 MB track to its sectors.
- `BM_ScpTrackDecode`: decodes an SCP file of two revolutions of a 1.44 MB track to its sectors.
- `BM_MsaEncode` and `BM_MsaDecode`: encode a 720 KB Atari ST image as an MSA file, and decode it.
- `BM_HfeDecode`: decode the MFM tracks of an HFE file of a 1440 KiB floppy (80 cylinders, 2 sides, 18 sectors) into a flat image.
- `BM_HfeDecodeFm`: decode the FM tracks of an HFE file of a two-sided 8-inch floppy.
- `BM_ImdDecode`: decode an ImageDisk file of the same floppy.
- `BM_QdosOpenRead` and `BM_QdosMake`: open a Fairlight CMI disk and read its 20 voices, and make this disk.
- `BM_AkaiMake` and `BM_EnsoniqMake`: make an Akai floppy with 40 samples, and an Ensoniq floppy with 30 instruments.
- `BM_CpmOpen`: open a CP/M disk of 720 KB with 256 files (a full directory), list the files and read each one.
- `BM_D88Decode`: decode a D88 image of a 1.2 MB PC-98 disk (77 cylinders, 2 sides, 8 sectors of 1024 bytes) into a flat image.
- `BM_FatOpenWalk`: open a FAT32 volume of 128 MiB and walk its 1000 files in 20 folders.
- `BM_FatRead`: read a file of 32 MiB from a FAT32 volume in parts of 64 KiB.
- `BM_FatImageFill`: make a 1.44 MB floppy image and put 200 files of 6 KiB with long names in 10 folders.
- `BM_FatDeletedScan`: find 1000 deleted files of a FAT32 volume with `FatVolume::deleted` (long names, free clusters, and the check of the data).
- `BM_ExfatDeletedScan`: find 1000 deleted files of an exFAT volume with `ExfatVolume::deleted` (the entry sets, their checksums, the free clusters and the check of the data).
- `BM_NtfsDeletedScan`: find 1000 deleted files of an NTFS volume with `NtfsVolume::deleted` (the MFT records, `$Bitmap`, the parent paths and the check of the data).
- `BM_LostFileSearch`: search 64 MiB for lost files, with a JPEG file of 64 KiB in each MiB.
- `BM_IsoRead`: read a file of 8 MiB in parts of 64 KiB.
- `BM_IsoBuildManyFiles`: build a volume with 1600 small files in 40 folders.
- `BM_IsoBuildData`: build a volume with one file of 8 MiB.
- `BM_UdfBridgeManyFiles`: build a bridge volume (ISO 9660, Joliet and UDF 2.01) with 1600 small files in 40 folders.
- `BM_SacdReadTrack`: read a stereo SACD track of 10 seconds as DSD.
- `BM_SacdSeekInDstTrack`: read 1 second of DST frames near the end of a track of 2 minutes.
- `BM_PhotoCd16Base`: decode a Photo CD picture at 16Base (3072 x 2048).
- `BM_PhotoCdBaseRgb`: turn a Base Photo CD picture (768 x 512) into RGB.
- `BM_PhotoCdEncode16Base`: encode a 16Base Image Pac from PhotoYCC planes.
- `BM_PhotoCdMakePac`: make a 16Base Image Pac from an RGB picture (fit, colour change and encode).
- `BM_CdSectorEncode`: encode 256 Mode 2 Form 1 sectors (EDC and parity).
- `BM_CdForm2Encode`: encode Mode 2 Form 2 sectors (EDC only).
- `BM_UdfWalk`: open a UDF 2.50 volume and walk 1600 files in 40 folders.
- `BM_UdfRead`: read a file of 8 MiB from a UDF volume in parts of 1 MiB.
- `BM_ExfatOpenWalk`: open an exFAT volume of 128 MiB and walk its 1000 files in 20 folders.
- `BM_ExfatRead`: read a file of 32 MiB along its FAT chain in parts of 64 KiB.
- `BM_NtfsOpenWalk`: open an NTFS volume of 96 MiB and walk its 1000 files in 20 folders.
- `BM_NtfsRead`: read a file of 32 MiB from an NTFS volume in parts of 64 KiB.
- `BM_Lznt1Decompress`: expand 4 MiB of LZNT1 data.
- `BM_Fat32Write`: write a FAT32 volume of 256 MiB with 1000 small files in 20 folders and one file of 32 MiB.
- `BM_WimSplit`: split a WIM image of 64 MiB into parts of 16 MiB and read all the parts in pieces of 1 MiB.
- `BM_ArchiveTarRead`: read a file of 32 MiB from a TAR archive in parts of 64 KiB.
- `BM_BinHexDecode`: decode a BinHex 4.0 file with a data fork of 4 MiB.
- `BM_CfbRead`: read a stream of 32 MiB from a compound file with 4 KiB sectors in parts of 64 KiB.
- `BM_SquashFsRead`: read a 16 MiB file of LZ4 blocks of 128 KiB from a SquashFS image in parts of 64 KiB.
- `BM_ChmRead`: read an 8 MiB file of the LZX section of a CHM file (64 KiB window and reset interval) in parts of 64 KiB.
- `BM_ArjRead/1` and `BM_ArjRead/4`: read an 8 MiB file of ARJ method 1 (LZH) and method 4 in parts of 64 KiB, with the CRC-32 check.
- `BM_StuffItMethod13`: expand an 8 MiB StuffIt fork of method 13 and check its CRC-16, read in parts of 64 KiB.
- `BM_Lz4Compress` and `BM_Lz4Decompress`: compress and expand a 16 MiB image in LZ4 blocks of 2048 bytes.
- `BM_PackedRead` and `BM_PackedWrite`: read and write a 16 MiB image as CSO, ZSO, DAX, gzip, bzip2 and ZIP.
- `BM_VirtualDiskRead` and `BM_VirtualDiskWrite`: read and write a 16 MiB image as a dynamic VHD, VHDX, VMDK, VDI and QCOW2 disk.
