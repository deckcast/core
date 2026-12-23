# SPDX-License-Identifier: GPL-3.0-or-later
# dc_backup: the parts of the backups of asset storage phase A6 that Keep uses: backup plans, the retention of database archives, and the encryption of archives (AES-256-GCM).

dc_add_library(backup
  SOURCES
    src/assets.cpp
    src/plans.cpp
    src/runner.cpp
    src/encrypt.cpp
    src/retention.cpp
  DEPS
    deckcast::base
    deckcast::db
    deckcast::assets
  PRIVATE_DEPS
    deckcast::openssl_crypto
    nlohmann_json::nlohmann_json
  TESTS
    tests/assets_test.cpp
    tests/plans_test.cpp
    tests/runner_test.cpp
    tests/encrypt_test.cpp
    tests/retention_test.cpp
  BENCHMARKS
    bench/backup_bench.cpp
  TEST_LOCK database_servers)

# The asset backup tests use the helpers of the dc_assets and dc_db tests, and the S3 service in
# memory of the dc_assets tests.
if(TARGET dc_backup_tests)
  target_include_directories(dc_backup_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/assets/tests
                                                     ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
# A backup to an object storage needs the object functions of dc_assets.
if(TARGET deckcast::object)
  target_compile_definitions(dc_backup PRIVATE DC_BACKUP_WITH_OBJECT=1)
  if(TARGET dc_backup_tests)
    target_compile_definitions(dc_backup_tests PRIVATE DC_BACKUP_TEST_WITH_OBJECT=1)
  endif()
endif()
