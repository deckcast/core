# SPDX-License-Identifier: GPL-3.0-or-later
# dc_backup: the parts of the backups of asset storage phase A6 that Keep uses: backup schedules with
# time zones, the retention of database archives, and the encryption of archives (AES-256-GCM).

dc_add_library(backup
  SOURCES
    src/encrypt.cpp
    src/retention.cpp
    src/schedule.cpp
  DEPS
    deckcast::base
    deckcast::db
    deckcast::assets
  PRIVATE_DEPS
    deckcast::openssl_crypto
    nlohmann_json::nlohmann_json
  TESTS
    tests/encrypt_test.cpp
    tests/retention_test.cpp
    tests/schedule_test.cpp
  BENCHMARKS
    bench/backup_bench.cpp)

# The IANA time zones of C++20 (std::chrono::locate_zone). Some standard libraries do not have them
# yet; then only UTC and fixed offsets are available.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "${CMAKE_CXX_FLAGS}")
check_cxx_source_compiles([[
#include <chrono>
int main() {
    const auto* zone = std::chrono::locate_zone("UTC");
    return zone->get_info(std::chrono::sys_seconds{}).offset.count() == 0 ? 0 : 1;
}]] DC_HAVE_TZDB)
target_compile_definitions(dc_backup PRIVATE $<$<BOOL:${DC_HAVE_TZDB}>:DC_BACKUP_HAVE_TZDB=1>)
