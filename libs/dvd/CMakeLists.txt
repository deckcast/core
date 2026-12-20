# SPDX-License-Identifier: GPL-3.0-or-later
# dc_dvd: DVD-Video mastering: the project of a disc (menus, titles, chapters and playlists), its rules check, its
# project file, the menu player and the authoring of the VIDEO_TS folder (IFO files, NAV packs and sub-pictures).

dc_add_library(dvd
  SOURCES
    src/authoring.cpp
    src/check.cpp
    src/ifo.cpp
    src/navigation.cpp
    src/project.cpp
    src/project_file.cpp
    src/subpicture.cpp
    src/vm.cpp
    src/vob.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/authoring_test.cpp
    tests/check_test.cpp
    tests/navigation_test.cpp
    tests/project_file_test.cpp
    tests/project_test.cpp
    tests/vm_test.cpp
  BENCHMARKS
    bench/dvd_bench.cpp)
