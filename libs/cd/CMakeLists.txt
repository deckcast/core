# SPDX-License-Identifier: GPL-3.0-or-later
# dc_cd: CD drives and discs: MMC commands, TOC, Q sub-channel, CD-TEXT, disc IDs, AccurateRip, secure ripping, disc writing, read-back verification and disc copies.

dc_add_library(cd
  SOURCES
    src/accuraterip.cpp
    src/burn.cpp
    src/data_burn.cpp
    src/image_burn.cpp
    src/cdg.cpp
    src/subcode_modes.cpp
    src/cdtext.cpp
    src/copy.cpp
    src/crc.cpp
    src/ctdb.cpp
    src/ctdb_rs.cpp
    src/ddp.cpp
    src/disc_reader.cpp
    src/dpm.cpp
    src/drive.cpp
    src/drive_tools.cpp
    src/dvd_frame.cpp
    src/game_disc.cpp
    src/mmc.cpp
    src/offset.cpp
    src/pq_sheet.cpp
    src/subchannel.cpp
    src/rip_log.cpp
    src/ripper.cpp
    src/toc.cpp
    src/verify.cpp
  DEPS
    deckcast::base
    deckcast::formats
  TESTS
    tests/accuraterip_test.cpp
    tests/burn_test.cpp
    tests/data_burn_test.cpp
    tests/image_burn_test.cpp
    tests/cdg_test.cpp
    tests/subcode_modes_test.cpp
    tests/cdtext_test.cpp
    tests/copy_test.cpp
    tests/crc_test.cpp
    tests/ctdb_repair_test.cpp
    tests/ctdb_test.cpp
    tests/ddp_fuzz_test.cpp
    tests/ddp_test.cpp
    tests/disc_reader_test.cpp
    tests/dpm_test.cpp
    tests/drive_test.cpp
    tests/drive_tools_test.cpp
    tests/game_disc_test.cpp
    tests/mmc_test.cpp
    tests/offset_test.cpp
    tests/pq_sheet_test.cpp
    tests/rip_log_test.cpp
    tests/ripper_test.cpp
    tests/subchannel_test.cpp
    tests/toc_test.cpp
    tests/verify_test.cpp
  BENCHMARKS
    bench/cd_bench.cpp)

# The SCSI transport of each operating system.
if(WIN32)
  target_sources(dc_cd PRIVATE src/platform/windows/spti_transport.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_cd PRIVATE src/platform/linux/sg_transport.cpp)
elseif(APPLE)
  target_sources(dc_cd PRIVATE src/platform/macos/iokit_transport.cpp)
  target_link_libraries(dc_cd PRIVATE "-framework CoreFoundation" "-framework IOKit" "-framework DiskArbitration")
else()
  target_sources(dc_cd PRIVATE src/platform/other/no_transport.cpp)
endif()

# The CD+EG and CD+MIDI test vectors (see tests/subcode/README.md).
if(TARGET dc_cd_tests)
  target_compile_definitions(dc_cd_tests PRIVATE DC_CD_SUBCODE_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/subcode")
endif()
