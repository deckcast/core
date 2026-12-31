# SPDX-License-Identifier: GPL-3.0-or-later
# dc_fs: block sources and file systems of discs, disks and images. See docs/modules/fs.md and docs/specs/disc-storage.md.

dc_add_library(fs
  SOURCES
    src/block_sink.cpp
    src/block_source.cpp
    src/byte_source.cpp
    src/codecs.cpp
    src/image_io.cpp
    src/packed_image.cpp
    src/stream_image.cpp
    src/qcow.cpp
    src/vdi.cpp
    src/vhd.cpp
    src/vhdx.cpp
    src/virtual_disk.cpp
    src/vmdk.cpp
    src/volume.cpp
    src/cd_sector.cpp
    src/alcohol.cpp
    src/archive.cpp
    src/cfb_archive.cpp
    src/stuffit.cpp
    src/squashfs_archive.cpp
    src/chm_archive.cpp
    src/lzx.cpp
    src/lzh.cpp
    src/arj_archive.cpp
    src/mac_archive.cpp
    src/bin_cue.cpp
    src/clonecd.cpp
    src/disc_containers.cpp
    src/disc_image.cpp
    src/disc_text.cpp
    src/console_disc.cpp
    src/nintendo_disc.cpp
    src/opera.cpp
    src/track_volume.cpp
    src/xdvdfs.cpp
    src/dmg.cpp
    src/dmg_store.cpp
    src/el_torito.cpp
    src/ewf.cpp
    src/ewf_common.cpp
    src/ewf_logical.cpp
    src/ewf_write.cpp
    src/hfs.cpp
    src/hfsplus.cpp
    src/emu_e4.cpp
    src/ensoniq.cpp
    src/extent_read.cpp
    src/record_volume.cpp
    src/akai.cpp
    src/flux.cpp
    src/flux_map.cpp
    src/greaseweazle.cpp
    src/flux_sides.cpp
    src/kryoflux.cpp
    src/scp.cpp
    src/hfe.cpp
    src/imd.cpp
    src/qdos.cpp
    src/sector_grid.cpp
    src/cpm.cpp
    src/cpm_make.cpp
    src/pc98.cpp
    src/msa.cpp
    src/adfs.cpp
    src/amiga.cpp
    src/amiga_track.cpp
    src/apple2.cpp
    src/apple2_make.cpp
    src/d64.cpp
    src/iso9660.cpp
    src/iso_builder.cpp
    src/iso_session.cpp
    src/udf_descriptors.cpp
    src/udf_reader.cpp
    src/photo_cd.cpp
    src/photo_cd_writer.cpp
    src/fat32.cpp
    src/disc_crypto.cpp
    src/encrypted_disc.cpp
    src/game_containers.cpp
    src/wia.cpp
    src/chd.cpp
    src/flac_frame.cpp
    src/wii_cluster.cpp
    src/wii_u_disc.cpp
    src/fat_editor.cpp
    src/fat_image.cpp
    src/exfat_reader.cpp
    src/fat_chain.cpp
    src/fat_reader.cpp
    src/recover.cpp
    src/carve.cpp
    src/session_scan.cpp
    src/ntfs_reader.cpp
    src/partition.cpp
    src/isobuster.cpp
    src/nero.cpp
    src/discjuggler.cpp
    src/raw_image.cpp
    src/raw_scan.cpp
    src/scrambled_image.cpp
    src/toc_layout.cpp
    src/ntfs.cpp
    src/ntfs_blocks.cpp
    src/ntfs_build.cpp
    src/ntfs_records.cpp
    src/ntfs_resize.cpp
    src/ntfs_check.cpp
    src/ntfs_check_extend.cpp
    src/ntfs_check_index.cpp
    src/ntfs_repair.cpp
    src/ntfs_repair_index.cpp
    src/volume_checker.cpp
    src/fat_check.cpp
    src/exfat_check.cpp
    src/ext_check.cpp
    src/ext_check_dirs.cpp
    src/ext_repair.cpp
    src/hfs_checker.cpp
    src/hfsplus_check.cpp
    src/hfs_check.cpp
    src/hfs_repair.cpp
    src/hfsplus_repair.cpp
    src/removable_drive.cpp
    src/partition_layout.cpp
    src/labels/amiga_label.cpp
    src/labels/apple_label.cpp
    src/labels/atari_label.cpp
    src/labels/bsd_label.cpp
    src/labels/pc98_label.cpp
    src/labels/sgi_label.cpp
    src/labels/sun_label.cpp
    src/mbr_view.cpp
    src/partition_report.cpp
    src/report_text.cpp
    src/volume_probe.cpp
    src/volume_format.cpp
    src/volume_resize.cpp
    src/fat_resize.cpp
    src/exfat_resize.cpp
    src/ext_meta.cpp
    src/ext_resize.cpp
    src/swap_resize.cpp
    src/hfsplus_resize.cpp
    src/xfs_resize.cpp
    src/volume_writer.cpp
    src/mount_block.cpp
    src/volume_editor.cpp
    src/exfat_editor.cpp
    src/ntfs_editor.cpp
    src/file_drive.cpp
    src/sacd.cpp
    src/serial_port.cpp
    src/volume_header.cpp
    src/wim_split.cpp
  DEPS
    deckcast::base
    deckcast::formats
  TESTS
    tests/archive_test.cpp
    tests/bin_cue_test.cpp
    tests/cd_sector_test.cpp
    tests/disc_containers_test.cpp
    tests/disc_image_test.cpp
    tests/console_disc_test.cpp
    tests/game_volume_test.cpp
    tests/dmg_test.cpp
    tests/dmg_kinds_test.cpp
    tests/el_torito_test.cpp
    tests/ewf_test.cpp
    tests/isobuster_test.cpp
    tests/exfat_reader_test.cpp
    tests/fat_reader_test.cpp
    tests/carve_test.cpp
    tests/serial_port_test.cpp
    tests/session_scan_test.cpp
    tests/ntfs_reader_test.cpp
    tests/hfs_test.cpp
    tests/hfsplus_test.cpp
    tests/emu_e4_test.cpp
    tests/ensoniq_test.cpp
    tests/akai_test.cpp
    tests/flux_test.cpp
    tests/flux_map_test.cpp
    tests/greaseweazle_test.cpp
    tests/kryoflux_test.cpp
    tests/scp_test.cpp
    tests/hfe_test.cpp
    tests/imd_test.cpp
    tests/qdos_test.cpp
    tests/cpm_test.cpp
    tests/pc98_test.cpp
    tests/msa_test.cpp
    tests/adfs_test.cpp
    tests/amiga_test.cpp
    tests/amiga_track_test.cpp
    tests/apple2_test.cpp
    tests/d64_test.cpp
    tests/iso_session_test.cpp
    tests/iso9660_test.cpp
    tests/iso9660_fuzz_test.cpp
    tests/iso_build_test.cpp
    tests/udf_build_test.cpp
    tests/virtual_disk_test.cpp
    tests/udf_reader_test.cpp
    tests/volume_test.cpp
    tests/record_volume_test.cpp
    tests/checksum_test.cpp
    tests/encrypted_disc_test.cpp
    tests/game_containers_test.cpp
    tests/chd_test.cpp
    tests/packed_image_test.cpp
    tests/photo_cd_test.cpp
    tests/photo_cd_writer_test.cpp
    tests/raw_image_test.cpp
    tests/scrambled_image_test.cpp
    tests/fat32_test.cpp
    tests/fat_image_test.cpp
    tests/ntfs_test.cpp
    tests/volume_check_test.cpp
    tests/ntfs_repair_test.cpp
    tests/fat_check_test.cpp
    tests/ext_check_test.cpp
    tests/hfs_check_test.cpp
    tests/partition_test.cpp
    tests/partition_layout_test.cpp
    tests/partition_labels_test.cpp
    tests/erase_plan_test.cpp
    tests/volume_resize_test.cpp
    tests/volume_writer_test.cpp
    tests/mount_block_test.cpp
    tests/mbr_view_test.cpp
    tests/partition_report_test.cpp
    tests/volume_format_test.cpp
    tests/removable_drive_test.cpp
    tests/sacd_test.cpp
    tests/wim_split_test.cpp
  BENCHMARKS
    bench/fs_bench.cpp
    bench/game_disc_bench.cpp
    bench/image_pack_bench.cpp)

# The removable drive back end of each operating system.
if(WIN32)
  target_sources(dc_fs PRIVATE src/platform/windows/removable_windows.cpp src/platform/windows/serial_windows.cpp
                                src/platform/windows/volume_check_windows.cpp
                                src/platform/windows/mount_block_windows.cpp)
  target_link_libraries(dc_fs PRIVATE setupapi)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_fs PRIVATE src/platform/linux/removable_linux.cpp src/platform/linux/serial_linux.cpp
                                src/platform/posix/posix_drive.cpp src/platform/posix/posix_serial.cpp src/platform/other/volume_check_other.cpp
                                src/platform/linux/mount_block_linux.cpp)
elseif(APPLE)
  target_sources(dc_fs PRIVATE src/platform/macos/removable_macos.cpp src/platform/macos/serial_macos.cpp
                                src/platform/posix/posix_drive.cpp src/platform/posix/posix_serial.cpp src/platform/other/volume_check_other.cpp
                                src/platform/macos/mount_block_macos.cpp)
  target_link_libraries(dc_fs PRIVATE "-framework CoreFoundation" "-framework IOKit" "-framework DiskArbitration")
else()
  target_sources(dc_fs PRIVATE src/platform/other/removable_other.cpp src/platform/other/serial_other.cpp
                                src/platform/other/volume_check_other.cpp
                                src/platform/other/mount_block_other.cpp)
endif()

# The DMG reader and writer use zlib for zlib chunks (UDZO) when it is there.
if(TARGET deckcast::zlib)
  target_link_libraries(dc_fs PRIVATE deckcast::zlib)
  set(_dc_fs_zlib 1)
else()
  set(_dc_fs_zlib 0)
endif()
# The DMG reader and writer use bzip2 (UDBZ), liblzma (ULMO) and LZFSE (ULFO) when they are there.
foreach(lib bzip2 lzma lzfse)
  if(TARGET deckcast::${lib})
    target_link_libraries(dc_fs PRIVATE deckcast::${lib})
    set(_dc_fs_${lib} 1)
  else()
    set(_dc_fs_${lib} 0)
  endif()
endforeach()
# The SquashFS and RVZ readers use libzstd when it is there.
if(TARGET deckcast::zstd)
  target_link_libraries(dc_fs PRIVATE deckcast::zstd)
  set(_dc_fs_zstd 1)
else()
  set(_dc_fs_zstd 0)
endif()
# The archive reader uses libarchive for the formats that are not Macintosh formats when it is there.
if(TARGET deckcast::libarchive)
  target_link_libraries(dc_fs PRIVATE deckcast::libarchive)
  set(_dc_fs_libarchive 1)
  # The archive tests write their archives with libarchive.
  if(TARGET dc_fs_tests)
    target_link_libraries(dc_fs_tests PRIVATE deckcast::libarchive)
  endif()
else()
  set(_dc_fs_libarchive 0)
endif()
# The DMG tests use the byte stores of src/dmg_store.hpp.
if(TARGET dc_fs_tests)
  target_include_directories(dc_fs_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
# The DMG reader and writer and the readers of encrypted game discs use the crypto library of OpenSSL when it is there.
if(TARGET deckcast::openssl_crypto)
  target_link_libraries(dc_fs PRIVATE deckcast::openssl_crypto)
  set(_dc_fs_openssl 1)
else()
  set(_dc_fs_openssl 0)
endif()
foreach(target dc_fs dc_fs_tests dc_fs_bench)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE DC_FS_HAVE_ZLIB=${_dc_fs_zlib} DC_FS_HAVE_BZIP2=${_dc_fs_bzip2}
                                                 DC_FS_HAVE_LZMA=${_dc_fs_lzma} DC_FS_HAVE_LZFSE=${_dc_fs_lzfse}
                                                 DC_FS_HAVE_OPENSSL=${_dc_fs_openssl} DC_FS_HAVE_ZSTD=${_dc_fs_zstd}
                                                 DC_FS_HAVE_LIBARCHIVE=${_dc_fs_libarchive})
  endif()
endforeach()

# The Photo CD tests and benchmarks read the clean-room vectors in tests/photo_cd (gzip files).
foreach(target dc_fs_tests dc_fs_bench)
  if(TARGET ${target} AND TARGET deckcast::zlib)
    target_compile_definitions(${target} PRIVATE DC_PHOTO_CD_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/photo_cd")
    target_link_libraries(${target} PRIVATE deckcast::zlib)
  endif()
endforeach()

# The disc container tests read the clean-room vectors of BlindWrite and WinOnCD images in tests/disc_containers.
foreach(target dc_fs_tests dc_fs_bench)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE DC_DISC_CONTAINER_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/disc_containers")
  endif()
endforeach()

# dc_ntfs_sample: a VHD with an NTFS volume of sample files, which CI checks with chkdsk on Windows.
add_executable(dc_ntfs_sample tools/ntfs_sample.cpp)
target_link_libraries(dc_ntfs_sample PRIVATE deckcast::fs)

# dc_wim_split: splits a WIM image into .swm parts (split_wim()); CI on Windows applies the parts with DISM.
add_executable(dc_wim_split tools/wim_split.cpp)
target_link_libraries(dc_wim_split PRIVATE deckcast::fs)

# dc_disc_image: shows the layout of a disc image or writes it as a CloneCD image; CI checks the output with ccd2iso.
add_executable(dc_disc_image tools/disc_image.cpp)
target_link_libraries(dc_disc_image PRIVATE deckcast::fs)
# dc_dmg: reads and writes Apple disk images; CI on macOS compares them with hdiutil.
add_executable(dc_dmg tools/dmg_tool.cpp)
target_link_libraries(dc_dmg PRIVATE deckcast::fs)
# dc_fat_image: a drive image with one FAT32 partition; with --bios it has the BIOS boot code, which CI boots in QEMU.
add_executable(dc_fat_image tools/fat_image.cpp)
target_link_libraries(dc_fat_image PRIVATE deckcast::fs)
# dc_ewf: reads and writes EWF forensic images (E01, Ex01, L01); CI checks them with libewf as a black box.
add_executable(dc_ewf tools/ewf.cpp)
target_link_libraries(dc_ewf PRIVATE deckcast::fs)

# dc_image_pack: writes and reads compressed images (CSO, ZSO, DAX, GZ, BZ2, ZIP) and virtual disks (VHD, VHDX, VMDK,
# VDI, QCOW2); CI checks them with qemu-img, 7-Zip, gzip, bzip2, unzip and maxcso.
add_executable(dc_image_pack tools/image_pack.cpp)
target_link_libraries(dc_image_pack PRIVATE deckcast::fs)
