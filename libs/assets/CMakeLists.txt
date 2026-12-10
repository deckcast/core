# SPDX-License-Identifier: GPL-3.0-or-later
# dc_assets: asset storage across hosts, NAS units and caches (hosts, storages, mounts, assets,
# files, replicas and resolve) in a dc_db database, with BLAKE3 hashes, scans and the links of
# library tracks.

dc_add_library(assets
  SOURCES
    src/copy.cpp
    src/hash.cpp
    src/identity.cpp
    src/paths.cpp
    src/scan.cpp
    src/schema.cpp
    src/store.cpp
  DEPS
    deckcast::base
    deckcast::db
  PRIVATE_DEPS
    deckcast::blake3
  TESTS
    tests/adopt_test.cpp
    tests/copy_test.cpp
    tests/hash_test.cpp
    tests/identity_test.cpp
    tests/paths_test.cpp
    tests/resolve_test.cpp
    tests/scan_test.cpp
    tests/store_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/assets_bench.cpp)

if(TARGET dc_assets_tests)
  # The server tests use the server settings of the dc_db tests.
  target_include_directories(dc_assets_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
  # The test of adopt_tracks() makes its tracks with dc_library when the build has it. dc_assets
  # itself does not link dc_library.
  if(TARGET deckcast::library)
    target_link_libraries(dc_assets_tests PRIVATE deckcast::library)
    target_compile_definitions(dc_assets_tests PRIVATE DC_ASSETS_TEST_WITH_LIBRARY=1)
  endif()
endif()
