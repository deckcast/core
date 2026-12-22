# SPDX-License-Identifier: GPL-3.0-or-later
# dc_sacd: SACD mastering: the project of an SACD album (discs, areas, clips, tracks, index points and text), its rules
# check and its project file.

dc_add_library(sacd
  SOURCES
    src/check.cpp
    src/project.cpp
    src/project_file.cpp
  DEPS
    deckcast::base
    deckcast::dsp
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/check_test.cpp
    tests/project_file_test.cpp
    tests/project_test.cpp
  BENCHMARKS
    bench/sacd_bench.cpp)
