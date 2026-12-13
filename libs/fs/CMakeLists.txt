# SPDX-License-Identifier: GPL-3.0-or-later
# dc_fs: block sources and file systems of discs, disks and images. See docs/modules/fs.md and docs/specs/disc-storage.md.

dc_add_library(fs
  SOURCES
    src/block_sink.cpp
    src/block_source.cpp
    src/cd_sector.cpp
    src/el_torito.cpp
    src/iso9660.cpp
    src/iso_builder.cpp
    src/iso_session.cpp
    src/udf_descriptors.cpp
    src/photo_cd.cpp
    src/photo_cd_writer.cpp
    src/sacd.cpp
    src/volume_header.cpp
  DEPS
    deckcast::base
    deckcast::formats
  TESTS
    tests/cd_sector_test.cpp
    tests/el_torito_test.cpp
    tests/iso_session_test.cpp
    tests/iso9660_test.cpp
    tests/iso9660_fuzz_test.cpp
    tests/iso_build_test.cpp
    tests/udf_build_test.cpp
    tests/photo_cd_test.cpp
    tests/photo_cd_writer_test.cpp
    tests/sacd_test.cpp
  BENCHMARKS
    bench/fs_bench.cpp)

# The Photo CD tests and benchmarks read the clean-room vectors in tests/photo_cd (gzip files).
foreach(target dc_fs_tests dc_fs_bench)
  if(TARGET ${target} AND TARGET deckcast::zlib)
    target_compile_definitions(${target} PRIVATE DC_PHOTO_CD_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/photo_cd")
    target_link_libraries(${target} PRIVATE deckcast::zlib)
  endif()
endforeach()
