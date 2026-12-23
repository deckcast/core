# SPDX-License-Identifier: GPL-3.0-or-later
# A small project for kits_test.cmake. LIBRARY links to USED, and dc_check_kit_links() checks the link.
cmake_minimum_required(VERSION 3.25)
project(kit_links LANGUAGES NONE)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../Kits.cmake)

foreach(name IN ITEMS ${LIBRARY} ${USED})
  add_library(dc_${name} INTERFACE)
  add_library(deckcast::${name} ALIAS dc_${name})
  set_property(GLOBAL APPEND PROPERTY DC_CORE_LIBRARIES ${name})
endforeach()
target_link_libraries(dc_${LIBRARY} INTERFACE deckcast::${USED} deckcast::zlib)
dc_check_kit_links()
