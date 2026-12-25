# SPDX-License-Identifier: GPL-3.0-or-later
# dc_app: the frame of the DeckCast programs with a window. Layer 4: it uses only dc_ui and dc_base from core.

dc_add_library(app
  SOURCES
    src/application.cpp
    src/command.cpp
    src/file_types_page.cpp
    src/form.cpp
    src/hot_key.cpp
    src/main_window.cpp
    src/page.cpp
    src/panel_view.cpp
    src/pin.cpp
    src/repeat_choice.cpp
    src/screen_lock.cpp
    src/settings_window.cpp
    src/view_editor.cpp
    src/view_layout.cpp
    src/wall_clock.cpp
  DEPS
    deckcast::base
    deckcast::ui
  TESTS
    tests/application_test.cpp
    tests/command_test.cpp
    tests/file_types_page_test.cpp
    tests/form_test.cpp
    tests/golden_test.cpp
    tests/hot_key_test.cpp
    tests/kiosk_policy_test.cpp
    tests/main_window_test.cpp
    tests/page_test.cpp
    tests/panel_view_test.cpp
    tests/repeat_choice_test.cpp
    tests/screen_lock_test.cpp
    tests/settings_window_test.cpp
    tests/view_editor_test.cpp
    tests/view_layout_test.cpp
    tests/wall_clock_test.cpp
  BENCHMARKS
    bench/app_bench.cpp)

if(TARGET dc_app_tests)
  # The application tests use the fake window system of the dc_ui tests.
  target_include_directories(dc_app_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/ui/src ${PROJECT_SOURCE_DIR}/libs/ui/tests)
  target_compile_definitions(dc_app_tests PRIVATE DC_APP_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
                                                  DC_APP_KIOSK_DIR="${PROJECT_SOURCE_DIR}/resources/kiosk")
  # The lockdown files of docs/kiosk.md belong to the tests, so that a change of them runs only these tests in CI.
  file(GLOB_RECURSE _dc_app_kiosk_files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/resources/kiosk/*)
  target_sources(dc_app_tests PRIVATE ${_dc_app_kiosk_files})
  set_source_files_properties(${_dc_app_kiosk_files} PROPERTIES HEADER_FILE_ONLY ON)
endif()
