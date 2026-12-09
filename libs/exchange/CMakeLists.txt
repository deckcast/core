# SPDX-License-Identifier: GPL-3.0-or-later
# dc_exchange: import and export of the libraries of other programs (playlist files, rekordbox XML,
# Serato, SAM Broadcaster, Karma, Mp3tag and EAC) into a dc_library Library.

dc_add_library(exchange
  SOURCES
    src/common.cpp
    src/eac.cpp
    src/karma.cpp
    src/mp3tag.cpp
    src/playlist_file.cpp
    src/rekordbox.cpp
    src/sam_broadcaster.cpp
    src/serato.cpp
  DEPS
    deckcast::base
    deckcast::db
    deckcast::library
  PRIVATE_DEPS
    deckcast::pugixml
  TESTS
    tests/eac_test.cpp
    tests/karma_test.cpp
    tests/mp3tag_test.cpp
    tests/playlist_file_test.cpp
    tests/rekordbox_test.cpp
    tests/sam_broadcaster_test.cpp
    tests/serato_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/exchange_bench.cpp)

if(WIN32)
  # karma_data_folder() reads the Documents known folder.
  target_link_libraries(dc_exchange PRIVATE shell32 ole32 uuid)
endif()
if(TARGET dc_exchange_tests)
  # The SAM Broadcaster test uses the server settings of the dc_db tests.
  target_include_directories(dc_exchange_tests PRIVATE src ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
if(TARGET dc_exchange_bench)
  target_include_directories(dc_exchange_bench PRIVATE src)
endif()
