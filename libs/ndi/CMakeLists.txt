# SPDX-License-Identifier: GPL-3.0-or-later
# dc_ndi: NDI senders, finders and receivers for audio, video and metadata. It loads the NDI
# runtime library when the program runs, so the build needs no NDI file.

dc_add_library(ndi
  SOURCES
    src/convert.cpp
    src/metadata.cpp
    src/program.cpp
    src/runtime.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    ${CMAKE_DL_LIBS}
  TESTS
    tests/convert_test.cpp
    tests/metadata_test.cpp
    tests/program_test.cpp
    tests/runtime_test.cpp
  BENCHMARKS
    bench/ndi_bench.cpp)

if(TARGET dc_ndi_tests)
  target_include_directories(dc_ndi_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
