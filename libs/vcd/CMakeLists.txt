# SPDX-License-Identifier: GPL-3.0-or-later
# dc_vcd: Video CD 2.0 and Super Video CD mastering: the disc model with its playback control, the reader of MPEG
# program streams, the tables of the disc and the writer of its raw sectors.

dc_add_library(vcd
  SOURCES
    src/disc.cpp
    src/mpeg_stream.cpp
    src/still_stream.cpp
    src/tables.cpp
    src/writer.cpp
  DEPS
    deckcast::base
    deckcast::fs
  TESTS
    tests/mpeg_stream_test.cpp
    tests/still_stream_test.cpp
    tests/tables_test.cpp
    tests/writer_test.cpp
  BENCHMARKS
    bench/vcd_bench.cpp)

# dc_vcd_sample: makes a BIN and CUE image from MPEG files. The black-box checks read the image with other programs.
add_executable(dc_vcd_sample tools/vcd_sample.cpp)
target_link_libraries(dc_vcd_sample PRIVATE deckcast::vcd)
