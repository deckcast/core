# SPDX-License-Identifier: GPL-3.0-or-later
# dc_fs: block sources and file systems of discs, disks and images. See docs/modules/fs.md and docs/specs/disc-storage.md.

dc_add_library(fs
  SOURCES
    src/block_source.cpp
    src/iso9660.cpp
  DEPS
    deckcast::base
  TESTS
    tests/iso9660_test.cpp
    tests/iso9660_fuzz_test.cpp
  BENCHMARKS
    bench/fs_bench.cpp)
