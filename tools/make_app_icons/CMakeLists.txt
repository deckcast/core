# SPDX-License-Identifier: GPL-3.0-or-later
# dc_make_app_icons: writes the app icon files of the DeckCast programs. See docs/app-icons.md.

add_executable(dc_make_app_icons main.cpp)
target_link_libraries(dc_make_app_icons PRIVATE deckcast::ui)
dc_set_warnings(dc_make_app_icons)

# "cmake --build <dir> --target dc_update_app_icons" writes the files again after a change of the brand marks.
add_custom_target(dc_update_app_icons
  COMMAND dc_make_app_icons "${PROJECT_SOURCE_DIR}/resources/app-icons"
  COMMENT "Writing the app icon files into resources/app-icons"
  USES_TERMINAL
  VERBATIM)
