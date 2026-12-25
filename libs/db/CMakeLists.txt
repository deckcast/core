# SPDX-License-Identifier: GPL-3.0-or-later
# dc_db: one database API with back ends. SQLite is the default back end. The server back ends are
# optional: DC_WITH_MYSQL, DC_WITH_POSTGRESQL, DC_WITH_SQLSERVER and DC_WITH_FIREBIRD.

set(dc_db_sources src/archive.cpp src/change_tracked.cpp src/changes.cpp src/connection.cpp src/migrate.cpp src/pool.cpp src/portable_schema.cpp src/profile.cpp src/sqlite.cpp src/common.cpp src/dialect.cpp)
set(dc_db_private_deps deckcast::sqlite3 deckcast::zlib nlohmann_json::nlohmann_json)
if(DC_WITH_MYSQL)
  list(APPEND dc_db_sources src/mysql.cpp)
  list(APPEND dc_db_private_deps deckcast::mariadb)
endif()
if(DC_WITH_POSTGRESQL)
  list(APPEND dc_db_sources src/postgresql.cpp)
  list(APPEND dc_db_private_deps deckcast::libpq)
endif()
if(DC_WITH_FIREBIRD)
  # fbclient is loaded when the program runs, so there is no link dependency.
  list(APPEND dc_db_sources src/firebird.cpp)
  list(APPEND dc_db_private_deps ${CMAKE_DL_LIBS})
endif()
if(DC_WITH_SQLSERVER)
  list(APPEND dc_db_sources src/sqlserver.cpp)
  list(APPEND dc_db_private_deps deckcast::odbc)
endif()

dc_add_library(db
  SOURCES
    ${dc_db_sources}
  DEPS
    deckcast::base
  PRIVATE_DEPS
    ${dc_db_private_deps}
  TESTS
    tests/archive_test.cpp
    tests/change_tracked_test.cpp
    tests/changes_test.cpp
    tests/connection_test.cpp
    tests/migrate_test.cpp
    tests/pool_test.cpp
    tests/portable_schema_test.cpp
    tests/read_rows_test.cpp
    tests/profile_test.cpp
    tests/store_link_test.cpp
    tests/server_test.cpp
    tests/common_test.cpp
    tests/dialect_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/db_bench.cpp)

target_compile_definitions(dc_db PRIVATE
  $<$<BOOL:${DC_WITH_MYSQL}>:DC_DB_WITH_MYSQL=1>
  $<$<BOOL:${DC_WITH_POSTGRESQL}>:DC_DB_WITH_POSTGRESQL=1>
  $<$<BOOL:${DC_WITH_SQLSERVER}>:DC_DB_WITH_SQLSERVER=1>
  $<$<BOOL:${DC_WITH_FIREBIRD}>:DC_DB_WITH_FIREBIRD=1>)
# The tests and the benchmarks include the internal header of the shared helpers.
foreach(target dc_db_tests dc_db_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE src)
  endif()
endforeach()
# The archive test makes damaged archives with zlib.
if(TARGET dc_db_tests)
  target_link_libraries(dc_db_tests PRIVATE deckcast::zlib)
endif()
