# SPDX-License-Identifier: GPL-3.0-or-later
# dc_tags: read and write the metadata tags of audio files with TagLib, and read the DJ data that
# Serato DJ keeps in tags.

set(dc_tags_test_deps deckcast::formats deckcast::taglib)
if(TARGET dc_media)
  list(APPEND dc_tags_test_deps deckcast::media)
endif()

dc_add_library(tags
  SOURCES
    src/serato.cpp
    src/tags.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    deckcast::taglib
  TESTS
    tests/serato_test.cpp
    tests/tags_test.cpp
  TEST_DEPS
    ${dc_tags_test_deps}
  BENCHMARKS
    bench/tags_bench.cpp
  BENCH_DEPS
    deckcast::formats)

if(TARGET dc_tags_tests AND TARGET dc_media)
  target_compile_definitions(dc_tags_tests PRIVATE DC_TAGS_TEST_WITH_MEDIA=1)
endif()
