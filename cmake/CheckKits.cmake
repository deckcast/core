# SPDX-License-Identifier: GPL-3.0-or-later
# Checks the #include lines of the libraries against the kit rules of Kits.cmake.
# Usage: cmake -P cmake/CheckKits.cmake
cmake_minimum_required(VERSION 3.25)
include(${CMAKE_CURRENT_LIST_DIR}/Kits.cmake)

cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH root)
dc_check_kit_includes(${root} errors)
if(errors)
  list(JOIN errors "\n  " text)
  message(FATAL_ERROR "The #include lines break the kit rules:\n  ${text}")
endif()
message(STATUS "The #include lines agree with the kit rules.")
