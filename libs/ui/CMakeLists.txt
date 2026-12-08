# SPDX-License-Identifier: GPL-3.0-or-later
# dc_ui: the DeckCast UI toolkit. Layer 4: it uses only dc_base from core.
# This part is milestone U1: drawing, text, the widget tree, layout, input, focus and the first widgets.
# The native window backends (Win32, Cocoa, X11, Wayland) and the GPU surfaces come in the next parts.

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
    src/font.cpp
    src/icon.cpp
    src/image.cpp
    src/label.cpp
    src/layout.cpp
    src/meter.cpp
    src/path.cpp
    src/root.cpp
    src/surface.cpp
    src/theme.cpp
    src/thorvg_painter.cpp
    src/value.cpp
    src/widget.cpp
    ${DC_UI_FONT_CPP}
  DEPS
    deckcast::base
  PRIVATE_DEPS
    deckcast::thorvg
    deckcast::stb
    Freetype::Freetype
    harfbuzz::harfbuzz
  TESTS
    tests/font_test.cpp
    tests/geometry_test.cpp
    tests/gallery.cpp
    tests/golden_test.cpp
    tests/image_test.cpp
    tests/input_test.cpp
    tests/layout_test.cpp
    tests/meter_test.cpp
    tests/theme_test.cpp
    tests/widgets_test.cpp
  BENCHMARKS
    bench/ui_bench.cpp
    tests/gallery.cpp)

if(TARGET dc_ui_tests)
  target_compile_definitions(dc_ui_tests PRIVATE DC_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
endif()
