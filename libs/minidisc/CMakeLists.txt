# SPDX-License-Identifier: GPL-3.0-or-later
# dc_minidisc: MiniDisc mastering and ripping: titles and groups, the UTOC, the track layout of a disc,
# AEA (ATRAC1) files, the NetMD USB protocol and the NetMD download.

dc_add_library(minidisc
  SOURCES
    src/aea.cpp
    src/des.cpp
    src/layout.cpp
    src/netmd.cpp
    src/netmd_download.cpp
    src/titles.cpp
    src/utoc.cpp
  DEPS
    deckcast::base
  TESTS
    tests/aea_test.cpp
    tests/des_test.cpp
    tests/layout_test.cpp
    tests/netmd_download_test.cpp
    tests/netmd_keys_test.cpp
    tests/netmd_test.cpp
    tests/titles_test.cpp
    tests/utoc_test.cpp
  BENCHMARKS
    bench/minidisc_bench.cpp)

# The NetMD download keys: from a key file at configure time, never from the source tree.
set(DC_NETMD_KEY_FILE "$ENV{DC_NETMD_KEY_FILE}" CACHE FILEPATH
  "The NetMD key file (\"name = hex\" lines) to build in. Keep it out of the source tree. Empty: no NetMD download")
set(_dc_netmd_keys_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/netmd_keys.cpp")
set(OUTPUT "${_dc_netmd_keys_cpp}")
include(${CMAKE_CURRENT_SOURCE_DIR}/netmd_keys.cmake)
if(DC_NETMD_KEY_FILE)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DC_NETMD_KEY_FILE}")
endif()
target_sources(dc_minidisc PRIVATE "${_dc_netmd_keys_cpp}")
