# SPDX-License-Identifier: GPL-3.0-or-later
# Example programs. They show how to use the core libraries.

if(TARGET dc_media)
  add_executable(dc_play play/main.cpp)
  target_link_libraries(dc_play PRIVATE deckcast::audio)
  dc_set_warnings(dc_play)
endif()
