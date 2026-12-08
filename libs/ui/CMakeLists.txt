# SPDX-License-Identifier: GPL-3.0-or-later
# dc_ui: the DeckCast UI toolkit. Layer 4: it uses only dc_base from core.
# Milestone U1: drawing, text, the widget tree, layout, input, focus, the first widgets, and native windows on
# Win32, Cocoa and X11 with the CPU renderer. Wayland and the GPU surfaces come in the next parts.

# The window backend: auto selects Win32, Cocoa or X11 for the target system. none builds dc_ui with no windows.
set(DC_UI_BACKEND "auto" CACHE STRING "Window backend of dc_ui: auto, win32, cocoa, x11 or none")
set_property(CACHE DC_UI_BACKEND PROPERTY STRINGS auto win32 cocoa x11 none)
set(_dc_ui_backend ${DC_UI_BACKEND})
if(_dc_ui_backend STREQUAL "auto")
  if(WIN32)
    set(_dc_ui_backend win32)
  elseif(APPLE)
    set(_dc_ui_backend cocoa)
  else()
    find_package(X11)
    if(X11_FOUND AND X11_Xkb_FOUND)
      set(_dc_ui_backend x11)
    else()
      message(STATUS "dc_ui: no X11 development files; windows are not available in this build.")
      set(_dc_ui_backend none)
    endif()
  endif()
endif()
if(_dc_ui_backend STREQUAL "cocoa")
  enable_language(OBJCXX)
endif()
message(STATUS "dc_ui window backend: ${_dc_ui_backend}")

# The built-in font becomes a C++ array at build time.
set(DC_UI_FONT ${CMAKE_CURRENT_SOURCE_DIR}/fonts/Archivo-Variable.ttf)
set(DC_UI_FONT_CPP ${CMAKE_CURRENT_BINARY_DIR}/archivo_font.cpp)
add_custom_command(
  OUTPUT ${DC_UI_FONT_CPP}
  COMMAND ${CMAKE_COMMAND} -DINPUT=${DC_UI_FONT} -DOUTPUT=${DC_UI_FONT_CPP}
          -DNAMESPACE=dc::ui::detail -DSYMBOL=archivo_ttf -P ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
  DEPENDS ${DC_UI_FONT} ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
  COMMENT "Embedding the Archivo font in dc_ui"
  VERBATIM)

dc_add_library(ui
  SOURCES
    src/button.cpp
    src/choice.cpp
    src/containers.cpp
    src/font.cpp
    src/gl_surface.cpp
    src/icon.cpp
    src/image.cpp
    src/label.cpp
    src/layout.cpp
    src/meter.cpp
    src/path.cpp
    src/popup.cpp
    src/root.cpp
    src/list.cpp
    src/lyrics.cpp
    src/schedule.cpp
    src/scroll.cpp
    src/table.cpp
    src/surface.cpp
    src/text_area.cpp
    src/text_field.cpp
    src/text_wrap.cpp
    src/theme.cpp
    src/thorvg_painter.cpp
    src/value.cpp
    src/widget.cpp
    src/window.cpp
    ${DC_UI_FONT_CPP}
  DEPS
    deckcast::base
  PRIVATE_DEPS
    deckcast::thorvg
    deckcast::stb
    Freetype::Freetype
    harfbuzz::harfbuzz
  TESTS
    tests/containers_test.cpp
    tests/font_test.cpp
    tests/geometry_test.cpp
    tests/gallery.cpp
    tests/golden_test.cpp
    tests/image_test.cpp
    tests/input_test.cpp
    tests/layout_test.cpp
    tests/meter_test.cpp
    tests/popup_test.cpp
    tests/list_test.cpp
    tests/ime_test.cpp
    tests/schedule_test.cpp
    tests/scroll_test.cpp
    tests/text_cache_test.cpp
    tests/text_field_test.cpp
    tests/text_test.cpp
    tests/theme_test.cpp
    tests/widgets_test.cpp
    tests/window_test.cpp
  BENCHMARKS
    bench/ui_bench.cpp
    tests/gallery.cpp)

if(_dc_ui_backend STREQUAL "win32")
  target_sources(dc_ui PRIVATE src/platform/win32.cpp)
  target_link_libraries(dc_ui PRIVATE user32 gdi32 imm32 opengl32)
elseif(_dc_ui_backend STREQUAL "cocoa")
  target_sources(dc_ui PRIVATE src/platform/cocoa.mm)
  set_source_files_properties(src/platform/cocoa.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(dc_ui PRIVATE "-framework Cocoa" "-framework QuartzCore")
elseif(_dc_ui_backend STREQUAL "x11")
  find_package(X11 REQUIRED)
  target_sources(dc_ui PRIVATE src/platform/x11.cpp)
  target_link_libraries(dc_ui PRIVATE X11::X11)
  if(TARGET dc_ui_tests)
    target_compile_definitions(dc_ui_tests PRIVATE DC_UI_TEST_X11)
    target_link_libraries(dc_ui_tests PRIVATE X11::X11)
  endif()
elseif(_dc_ui_backend STREQUAL "none")
  target_sources(dc_ui PRIVATE src/platform/none.cpp)
else()
  message(FATAL_ERROR "dc_ui: unknown window backend '${_dc_ui_backend}'.")
endif()

if(TARGET dc_ui_bench)
  # BM_TextCacheMiss uses the private text cache.
  target_include_directories(dc_ui_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(dc_ui_bench PRIVATE deckcast::thorvg)
endif()

if(TARGET dc_ui_tests)
  target_compile_definitions(dc_ui_tests PRIVATE DC_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
  # The window tests use the private platform interface to make a fake window system.
  target_include_directories(dc_ui_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The text cache tests use the ThorVG painter header.
  target_link_libraries(dc_ui_tests PRIVATE deckcast::thorvg)
endif()
