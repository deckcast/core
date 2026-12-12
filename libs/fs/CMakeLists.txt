# SPDX-License-Identifier: GPL-3.0-or-later
# dc_fs: block sources and file systems of discs, disks and images. See docs/modules/fs.md and docs/specs/disc-storage.md.

dc_add_library(fs
  SOURCES
    src/block_sink.cpp
    src/block_source.cpp
    src/cdi.cpp
    src/cdi_plan.cpp
    src/iso9660.cpp
    src/iso_builder.cpp
    src/sacd.cpp
    src/volume_header.cpp
  DEPS
    deckcast::base
    deckcast::formats
  TESTS
    tests/cdi_test.cpp
    tests/cdi_plan_test.cpp
    tests/iso9660_test.cpp
    tests/iso9660_fuzz_test.cpp
    tests/iso_build_test.cpp
    tests/sacd_test.cpp
  BENCHMARKS
    bench/fs_bench.cpp)
