# SPDX-License-Identifier: GPL-3.0-or-later
# Finds third-party libraries. vcpkg supplies them in normal builds.
# With DC_FETCH_DEPS=ON, FetchContent downloads a missing library instead.

include(FetchContent)

find_package(Threads REQUIRED)

find_package(nlohmann_json 3.11 CONFIG QUIET)
if(NOT nlohmann_json_FOUND)
  if(NOT DC_FETCH_DEPS)
    message(FATAL_ERROR "nlohmann_json not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
  endif()
  FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
  FetchContent_MakeAvailable(nlohmann_json)
endif()

if(DC_BUILD_TESTS)
  find_package(GTest 1.14 CONFIG QUIET)
  if(NOT GTest_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "GoogleTest not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/releases/download/v1.15.2/googletest-1.15.2.tar.gz
      URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926)
    FetchContent_MakeAvailable(googletest)
    if(NOT TARGET GTest::gtest_main)
      add_library(GTest::gtest_main ALIAS gtest_main)
    endif()
  endif()
endif()
