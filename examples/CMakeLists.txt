# SPDX-License-Identifier: GPL-3.0-or-later
# Example programs. They show how to use the core libraries.

if(TARGET dc_media AND TARGET dc_audio)
  add_executable(dc_play play/main.cpp)
  target_link_libraries(dc_play PRIVATE deckcast::audio)
  dc_set_warnings(dc_play)
endif()

if(TARGET dc_ui)
  add_executable(dc_ui_gallery ui_gallery/main.cpp ${PROJECT_SOURCE_DIR}/libs/ui/tests/gallery.cpp)
  target_link_libraries(dc_ui_gallery PRIVATE deckcast::ui)
  dc_set_warnings(dc_ui_gallery)

  add_executable(dc_ui_demo ui_demo/main.cpp ${PROJECT_SOURCE_DIR}/libs/ui/tests/gallery.cpp)
  target_link_libraries(dc_ui_demo PRIVATE deckcast::ui)
  dc_set_warnings(dc_ui_demo)
endif()
