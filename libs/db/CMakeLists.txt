# SPDX-License-Identifier: GPL-3.0-or-later
# dc_db: one database API with back ends. SQLite is the default back end.

dc_add_library(db
  SOURCES
    src/connection.cpp
    src/migrate.cpp
    src/pool.cpp
    src/sqlite.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    deckcast::sqlite3
  TESTS
    tests/connection_test.cpp
    tests/migrate_test.cpp
    tests/pool_test.cpp
  BENCHMARKS
    bench/db_bench.cpp)
