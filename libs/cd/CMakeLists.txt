# SPDX-License-Identifier: GPL-3.0-or-later
# dc_cd: CD drives and discs: MMC commands, TOC, Q sub-channel, CD-TEXT, disc IDs and AccurateRip.

dc_add_library(cd
  SOURCES
    src/accuraterip.cpp
    src/cdtext.cpp
    src/crc.cpp
    src/mmc.cpp
    src/subchannel.cpp
    src/toc.cpp
  DEPS
    deckcast::base
  TESTS
    tests/accuraterip_test.cpp
    tests/cdtext_test.cpp
    tests/crc_test.cpp
    tests/mmc_test.cpp
    tests/subchannel_test.cpp
    tests/toc_test.cpp
  BENCHMARKS
    bench/cd_bench.cpp)
