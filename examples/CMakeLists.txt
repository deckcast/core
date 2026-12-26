# SPDX-License-Identifier: GPL-3.0-or-later
# Example programs. They show how to use the core libraries.

if(TARGET dc_media AND TARGET dc_audio)
  add_executable(dc_play play/main.cpp)
  target_link_libraries(dc_play PRIVATE deckcast::audio)
  dc_set_warnings(dc_play)
endif()

if(TARGET dc_server)
  add_executable(dc_screen_desk screen_desk/main.cpp)
  target_link_libraries(dc_screen_desk PRIVATE deckcast::server)
  dc_set_warnings(dc_screen_desk)
endif()

if(TARGET dc_ui)
  add_executable(dc_ui_gallery ui_gallery/main.cpp ${PROJECT_SOURCE_DIR}/libs/ui/tests/gallery.cpp)
  target_link_libraries(dc_ui_gallery PRIVATE deckcast::ui)
  dc_set_warnings(dc_ui_gallery)

  add_executable(dc_ui_demo ui_demo/main.cpp ${PROJECT_SOURCE_DIR}/libs/ui/tests/gallery.cpp)
  target_link_libraries(dc_ui_demo PRIVATE deckcast::ui)
  dc_set_warnings(dc_ui_demo)
endif()

if(TARGET dc_stems)
  add_executable(dc_stems_separate stems/main.cpp)
  target_link_libraries(dc_stems_separate PRIVATE deckcast::stems deckcast::formats)
  dc_set_warnings(dc_stems_separate)
  # Windows finds a DLL only next to the program or on PATH. Copy onnxruntime.dll before the link.
  # Windows has an onnxruntime.dll of another version in System32, which the program must not load.
  if(WIN32)
    add_custom_command(TARGET dc_stems_separate PRE_LINK
      COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:dc_stems_separate> $<TARGET_FILE_DIR:dc_stems_separate>
      COMMAND_EXPAND_LISTS)
  endif()
endif()
