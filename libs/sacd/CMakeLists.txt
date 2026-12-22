# SPDX-License-Identifier: GPL-3.0-or-later
# dc_sacd: SACD mastering: the project of an SACD album (discs, areas, clips, tracks, index points and text), its rules
# check, its project file, the render of the DSD of its areas and the SACD image writer.

dc_add_library(sacd
  SOURCES
    src/area_lists.cpp
    src/check.cpp
    src/image.cpp
    src/project.cpp
    src/project_file.cpp
    src/render.cpp
  DEPS
    deckcast::base
    deckcast::dsp
    deckcast::formats
    deckcast::fs
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/check_test.cpp
    tests/image_test.cpp
    tests/project_file_test.cpp
    tests/project_test.cpp
    tests/render_test.cpp
  BENCHMARKS
    bench/sacd_bench.cpp)
