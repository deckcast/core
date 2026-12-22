# SPDX-License-Identifier: GPL-3.0-or-later
# dc_dvd: DVD-Video mastering: the project of a disc (menus, titles, chapters and playlists), its rules check, its
# project file, the menu player and the authoring of the VIDEO_TS folder (IFO files, NAV packs and sub-pictures).

dc_add_library(dvd
  SOURCES
    src/audio_ts.cpp
    src/dvd_audio_channels.cpp
    src/authoring.cpp
    src/check.cpp
    src/ifo.cpp
    src/ifo_read.cpp
    src/import.cpp
    src/layer_break.cpp
    src/navigation.cpp
    src/project.cpp
    src/project_file.cpp
    src/script_text.cpp
    src/program_stream.cpp
    src/subpicture.cpp
    src/vm.cpp
    src/vob.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/audio_ts_test.cpp
    tests/dvd_audio_channels_test.cpp
    tests/authoring_test.cpp
    tests/ifo_read_test.cpp
    tests/import_test.cpp
    tests/check_test.cpp
    tests/layer_break_test.cpp
    tests/navigation_test.cpp
    tests/project_file_test.cpp
    tests/program_stream_test.cpp
    tests/project_test.cpp
    tests/script_text_test.cpp
    tests/vm_test.cpp
  BENCHMARKS
    bench/dvd_bench.cpp)

# dc_dvd_sample: authors a sample VIDEO_TS folder from encoded streams; CI plays it with lsdvd and libdvdnav.
add_executable(dc_dvd_sample tools/dvd_sample.cpp)
target_link_libraries(dc_dvd_sample PRIVATE deckcast::dvd)
