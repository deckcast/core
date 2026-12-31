# SPDX-License-Identifier: GPL-3.0-or-later
# dc_ui: the DeckCast UI toolkit. Layer 4: it uses only dc_base from core.
# Milestone U1: drawing, text, the widget tree, layout, input, focus, the first widgets, and native windows on
# Win32, Cocoa, X11 and Wayland.

# The window backend: auto selects Win32, Cocoa, or Wayland and X11 for the target system. On Linux and the BSDs,
# auto builds Wayland and X11 when their development files are there, and the app picks one when it starts. x11 and
# wayland build only one of them. none builds dc_ui with no windows.
set(DC_UI_BACKEND "auto" CACHE STRING "Window backend of dc_ui: auto, win32, cocoa, x11, wayland or none")
set_property(CACHE DC_UI_BACKEND PROPERTY STRINGS auto win32 cocoa x11 wayland none)
set(_dc_ui_backend ${DC_UI_BACKEND})
set(_dc_ui_x11 OFF)
set(_dc_ui_wayland OFF)

# Finds the Wayland client libraries, xkbcommon, the protocol files and wayland-scanner. Sets _dc_ui_wayland_found.
macro(dc_ui_find_wayland)
  set(_dc_ui_wayland_found OFF)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(DC_UI_WAYLAND QUIET IMPORTED_TARGET wayland-client wayland-cursor xkbcommon)
    pkg_get_variable(DC_UI_WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
    find_program(DC_UI_WAYLAND_SCANNER wayland-scanner)
    if(DC_UI_WAYLAND_FOUND AND DC_UI_WAYLAND_PROTOCOLS AND DC_UI_WAYLAND_SCANNER)
      set(_dc_ui_wayland_found ON)
    endif()
  endif()
endmacro()

if(_dc_ui_backend STREQUAL "auto")
  if(WIN32)
    set(_dc_ui_backend win32)
  elseif(APPLE)
    set(_dc_ui_backend cocoa)
  else()
    find_package(X11)
    if(X11_FOUND AND X11_Xkb_FOUND)
      set(_dc_ui_x11 ON)
    endif()
    dc_ui_find_wayland()
    set(_dc_ui_wayland ${_dc_ui_wayland_found})
    if(_dc_ui_x11 OR _dc_ui_wayland)
      set(_dc_ui_backend unix)
    else()
      message(STATUS "dc_ui: no X11 or Wayland development files; windows are not available in this build.")
      set(_dc_ui_backend none)
    endif()
  endif()
elseif(_dc_ui_backend STREQUAL "x11")
  set(_dc_ui_x11 ON)
  set(_dc_ui_backend unix)
elseif(_dc_ui_backend STREQUAL "wayland")
  dc_ui_find_wayland()
  if(NOT _dc_ui_wayland_found)
    message(FATAL_ERROR "dc_ui: the Wayland backend needs wayland-client, wayland-cursor, xkbcommon, "
                        "wayland-protocols and wayland-scanner.")
  endif()
  set(_dc_ui_wayland ON)
  set(_dc_ui_backend unix)
endif()
if(_dc_ui_backend STREQUAL "cocoa")
  enable_language(OBJCXX)
endif()
message(STATUS "dc_ui window backend: ${_dc_ui_backend} (X11: ${_dc_ui_x11}, Wayland: ${_dc_ui_wayland})")

# The built-in font becomes a C++ array at build time. The About box of each program lists it. See cmake/About.cmake.
dc_about_add_component(NAME Archivo KIND font LICENSE OFL-1.1 HOMEPAGE https://github.com/Omnibus-Type/Archivo
                       LICENSE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/OFL.txt")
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
    src/about.cpp
    src/acoustid_logo.cpp
    src/app_icon.cpp
    src/brand.cpp
    src/button.cpp
    src/choice.cpp
    src/containers.cpp
    src/deck.cpp
    src/file_dialog.cpp
    src/font.cpp
    src/gl_surface.cpp
    src/icon.cpp
    src/image.cpp
    src/image_view.cpp
    src/label.cpp
    src/layout.cpp
    src/meter.cpp
    src/path.cpp
    src/popup.cpp
    src/qr_view.cpp
    src/question.cpp
    src/root.cpp
    src/access.cpp
    src/list.cpp
    src/lyrics.cpp
    src/schedule.cpp
    src/scroll.cpp
    src/table.cpp
    src/surface.cpp
    src/editable_text.cpp
    src/text_area.cpp
    src/text_field.cpp
    src/text_wrap.cpp
    src/theme.cpp
    src/theme_file.cpp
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
    tests/about_test.cpp
    tests/acoustid_logo_test.cpp
    tests/app_icon_test.cpp
    tests/brand_test.cpp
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
    tests/access_test.cpp
    tests/deck_test.cpp
    tests/file_dialog_test.cpp
    tests/ime_test.cpp
    tests/schedule_test.cpp
    tests/system_keys_test.cpp
    tests/scroll_test.cpp
    tests/text_cache_test.cpp
    tests/text_field_test.cpp
    tests/test_images.cpp
    tests/text_test.cpp
    tests/theme_file_test.cpp
    tests/theme_test.cpp
    tests/image_view_test.cpp
    tests/qr_view_test.cpp
    tests/question_test.cpp
    tests/widgets_test.cpp
    tests/window_test.cpp
  BENCHMARKS
    bench/ui_bench.cpp
    tests/gallery.cpp
    tests/test_images.cpp)

if(_dc_ui_backend STREQUAL "win32")
  target_sources(dc_ui PRIVATE src/platform/win32.cpp src/platform/win32_file_dialog.cpp)
  target_link_libraries(dc_ui PRIVATE user32 gdi32 advapi32 imm32 opengl32 ole32 shell32 uuid)
elseif(_dc_ui_backend STREQUAL "cocoa")
  target_sources(dc_ui PRIVATE src/platform/cocoa.mm)
  set_source_files_properties(src/platform/cocoa.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(dc_ui PRIVATE "-framework Cocoa" "-framework QuartzCore" "-framework Carbon"
                                     "-Wl,-weak_framework,UniformTypeIdentifiers")
elseif(_dc_ui_backend STREQUAL "unix")
  # The file dialogs use the FileChooser portal through libdbus, which dc_ui loads at run time.
  target_sources(dc_ui PRIVATE src/platform/unix.cpp src/platform/portal.cpp)
  target_link_libraries(dc_ui PRIVATE ${CMAKE_DL_LIBS})
  if(TARGET dc_ui_tests)
    target_compile_definitions(dc_ui_tests PRIVATE DC_UI_TEST_PORTAL)
  endif()
  if(_dc_ui_x11)
    find_package(X11 REQUIRED)
    target_sources(dc_ui PRIVATE src/platform/x11.cpp)
    target_link_libraries(dc_ui PRIVATE X11::X11)
    target_compile_definitions(dc_ui PRIVATE DC_UI_HAS_X11)
    if(TARGET dc_ui_tests)
      target_compile_definitions(dc_ui_tests PRIVATE DC_UI_TEST_X11)
      target_link_libraries(dc_ui_tests PRIVATE X11::X11)
    endif()
  endif()
  if(_dc_ui_wayland)
    # wayland-scanner makes the C code and the headers of the protocols that are not in libwayland-client.
    enable_language(C)
    set(_dc_ui_wl_dir ${CMAKE_CURRENT_BINARY_DIR}/wayland)
    set(_dc_ui_wl_sources)
    foreach(_proto stable/xdg-shell/xdg-shell.xml unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
                   unstable/text-input/text-input-unstable-v3.xml
                   unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml)
      get_filename_component(_name ${_proto} NAME_WE)
      set(_xml ${DC_UI_WAYLAND_PROTOCOLS}/${_proto})
      add_custom_command(
        OUTPUT ${_dc_ui_wl_dir}/${_name}-client-protocol.h ${_dc_ui_wl_dir}/${_name}-protocol.c
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_dc_ui_wl_dir}
        COMMAND ${DC_UI_WAYLAND_SCANNER} client-header ${_xml} ${_dc_ui_wl_dir}/${_name}-client-protocol.h
        COMMAND ${DC_UI_WAYLAND_SCANNER} private-code ${_xml} ${_dc_ui_wl_dir}/${_name}-protocol.c
        DEPENDS ${_xml}
        VERBATIM)
      list(APPEND _dc_ui_wl_sources ${_dc_ui_wl_dir}/${_name}-client-protocol.h ${_dc_ui_wl_dir}/${_name}-protocol.c)
    endforeach()
    add_library(dc_ui_wayland_protocols OBJECT ${_dc_ui_wl_sources})
    set_target_properties(dc_ui_wayland_protocols PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(dc_ui_wayland_protocols PRIVATE PkgConfig::DC_UI_WAYLAND)
    target_sources(dc_ui PRIVATE src/platform/wayland.cpp src/platform/xkb_keyboard.cpp
                                 $<TARGET_OBJECTS:dc_ui_wayland_protocols>)
    add_dependencies(dc_ui dc_ui_wayland_protocols)
    target_include_directories(dc_ui PRIVATE ${_dc_ui_wl_dir})
    target_link_libraries(dc_ui PRIVATE PkgConfig::DC_UI_WAYLAND)
    target_compile_definitions(dc_ui PRIVATE DC_UI_HAS_WAYLAND)
    if(TARGET dc_ui_tests)
      target_compile_definitions(dc_ui_tests PRIVATE DC_UI_TEST_WAYLAND)
      target_sources(dc_ui_tests PRIVATE tests/wayland_test.cpp)
    endif()
  endif()
elseif(_dc_ui_backend STREQUAL "none")
  set(DC_UI_HAS_ACCESSKIT OFF)
  target_sources(dc_ui PRIVATE src/platform/none.cpp)
else()
  message(FATAL_ERROR "dc_ui: unknown window backend '${_dc_ui_backend}'.")
endif()

# The screen reader adapters of AccessKit, for the window backends. See cmake/AccessKit.cmake.
if(DC_UI_HAS_ACCESSKIT)
  target_sources(dc_ui PRIVATE src/platform/accesskit_bridge.cpp)
  target_link_libraries(dc_ui PRIVATE deckcast::accesskit)
  target_compile_definitions(dc_ui PRIVATE DC_UI_HAS_ACCESSKIT)
  if(TARGET dc_ui_tests)
    target_compile_definitions(dc_ui_tests PRIVATE DC_UI_TEST_ACCESSKIT)
    target_link_libraries(dc_ui_tests PRIVATE deckcast::accesskit)
  endif()
endif()

if(TARGET dc_ui_bench)
  # BM_TextCacheMiss uses the private text cache.
  target_include_directories(dc_ui_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The image benchmarks encode their JPEG data with stb_image_write.
  target_link_libraries(dc_ui_bench PRIVATE deckcast::thorvg deckcast::stb)
endif()

if(TARGET dc_ui_tests)
  target_compile_definitions(dc_ui_tests PRIVATE DC_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
  # The app icon test compares the committed icon files with the brand marks.
  target_compile_definitions(dc_ui_tests PRIVATE DC_APP_ICONS_DIR="${PROJECT_SOURCE_DIR}/resources/app-icons")
  # The icon files are sources of the test, so that a pull request that changes them runs the test.
  file(GLOB_RECURSE _dc_app_icon_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/app-icons/*")
  target_sources(dc_ui_tests PRIVATE ${_dc_app_icon_files})
  set_source_files_properties(${_dc_app_icon_files} PROPERTIES HEADER_FILE_ONLY ON)
  # The window tests use the private platform interface to make a fake window system.
  target_include_directories(dc_ui_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  # The text cache tests use the ThorVG painter header.
  # The image tests encode their JPEG and PNG data with stb_image_write.
  target_link_libraries(dc_ui_tests PRIVATE deckcast::thorvg deckcast::stb)
endif()

# The AcoustID logo of acoustid_logo.cpp comes from the AcoustID server (MIT).
dc_about_add_component(NAME "AcoustID logo" KIND data LICENSE MIT HOMEPAGE https://acoustid.org
                       LICENSE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/acoustid-logo/LICENSE")
