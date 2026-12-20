# SPDX-License-Identifier: GPL-3.0-or-later
# dc_dvd: DVD-Video mastering: the project of a disc (menus, titles, chapters and playlists), its rules check and
# its project file.

dc_add_library(dvd
  SOURCES
    src/check.cpp
    src/navigation.cpp
    src/project.cpp
    src/project_file.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/check_test.cpp
    tests/navigation_test.cpp
    tests/project_file_test.cpp
    tests/project_test.cpp
  BENCHMARKS
    bench/dvd_bench.cpp)
