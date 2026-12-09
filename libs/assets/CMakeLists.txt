# SPDX-License-Identifier: GPL-3.0-or-later
# dc_assets: asset storage across hosts, NAS units and caches (hosts, storages, mounts, assets,
# files, replicas and resolve) in a dc_db database.

dc_add_library(assets
  SOURCES
    src/identity.cpp
    src/paths.cpp
    src/schema.cpp
    src/store.cpp
  DEPS
    deckcast::base
    deckcast::db
  TESTS
    tests/identity_test.cpp
    tests/paths_test.cpp
    tests/resolve_test.cpp
    tests/store_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/assets_bench.cpp)

if(TARGET dc_assets_tests)
  # The server tests use the server settings of the dc_db tests.
  target_include_directories(dc_assets_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
