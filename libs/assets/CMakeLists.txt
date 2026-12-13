# SPDX-License-Identifier: GPL-3.0-or-later
# dc_assets: asset storage across hosts, NAS units and caches (hosts, storages, mounts, assets,
# files, replicas and resolve) in a dc_db database, with BLAKE3 hashes, scans and the links of
# library tracks.

dc_add_library(assets
  SOURCES
    src/content.cpp
    src/copy.cpp
    src/hash.cpp
    src/identity.cpp
    src/ingest.cpp
    src/paths.cpp
    src/removable.cpp
    src/scan.cpp
    src/storage_files.cpp
    src/schema.cpp
    src/store.cpp
    src/volume.cpp
  DEPS
    deckcast::base
    deckcast::db
  PRIVATE_DEPS
    deckcast::blake3
  TESTS
    tests/adopt_test.cpp
    tests/content_test.cpp
    tests/copy_test.cpp
    tests/hash_test.cpp
    tests/identity_test.cpp
    tests/ingest_test.cpp
    tests/paths_test.cpp
    tests/removable_test.cpp
    tests/resolve_test.cpp
    tests/scan_test.cpp
    tests/store_test.cpp
    tests/storage_files_test.cpp
    tests/volume_test.cpp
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

# Object storages (spec section 16) need the S3 client of dc_object. A build without dc_net has no
# dc_object, and then dc_assets has no object.hpp functions.
if(TARGET deckcast::net)
  target_sources(dc_assets PRIVATE src/remote.cpp)
  target_link_libraries(dc_assets PUBLIC deckcast::net)
  target_compile_definitions(dc_assets PUBLIC DC_ASSETS_WITH_NET=1)
  if(TARGET dc_assets_tests)
    target_sources(dc_assets_tests PRIVATE tests/remote_test.cpp)
  endif()
endif()

if(TARGET deckcast::object)
  target_sources(dc_assets PRIVATE src/object.cpp)
  target_link_libraries(dc_assets PUBLIC deckcast::object)
  target_compile_definitions(dc_assets PUBLIC DC_ASSETS_WITH_OBJECT=1)
  if(TARGET dc_assets_tests)
    target_sources(dc_assets_tests PRIVATE tests/object_test.cpp)
  endif()
endif()
