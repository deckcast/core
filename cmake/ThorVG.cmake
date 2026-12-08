# SPDX-License-Identifier: GPL-3.0-or-later
# Builds ThorVG (MIT) from source as the static library dc_thorvg, for dc_ui.
#
# ThorVG has only a Meson build, and the vcpkg port does not let us choose the render engines.
# dc_ui needs the CPU engine now and the WebGPU engine later, with the same options on every
# platform so that the golden-image tests give the same pixels. This file compiles the ThorVG
# sources that dc_ui uses: the common code, the renderer, the CPU engine and the SVG and raw loaders.
# SIMD is off: the plain C++ raster code gives the same result on x86 and ARM.

FetchContent_Declare(thorvg
  GIT_REPOSITORY https://github.com/thorvg/thorvg.git
  GIT_TAG 47658a80842f3b3182aded036190edf459beabe7 # v1.1.4
  GIT_SHALLOW FALSE)
FetchContent_GetProperties(thorvg)
if(NOT thorvg_POPULATED)
  FetchContent_Populate(thorvg)
endif()

set(_tvg ${thorvg_SOURCE_DIR})
set(_tvg_config_dir ${CMAKE_CURRENT_BINARY_DIR}/thorvg-config)
file(WRITE ${_tvg_config_dir}/config.h.in
  "#pragma once\n"
  "#define THORVG_VERSION_STRING \"1.1.4\"\n"
  "#define THORVG_THREAD_SUPPORT 1\n"
  "#define THORVG_CPU_ENGINE_SUPPORT 1\n"
  "#define THORVG_PARTIAL_RENDER_SUPPORT 1\n"
  "#define THORVG_SVG_LOADER_SUPPORT 1\n"
  "#define THORVG_FILE_IO_SUPPORT 1\n"
  "#ifndef WIN32_LEAN_AND_MEAN\n"
  "#define WIN32_LEAN_AND_MEAN 1\n"
  "#endif\n")
configure_file(${_tvg_config_dir}/config.h.in ${_tvg_config_dir}/config.h COPYONLY)

file(GLOB _tvg_sources CONFIGURE_DEPENDS
  ${_tvg}/src/common/*.cpp
  ${_tvg}/src/renderer/*.cpp
  ${_tvg}/src/modules/raw/*.cpp
  ${_tvg}/src/modules/svg/*.cpp)
set(_tvg_cpu_sources
  ${_tvg}/src/renderer/cpu_engine/tvgSwBlendOp.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwFill.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwImage.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwMemPool.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwPostEffect.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwRaster.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwRasterCore.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwRenderer.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwRle.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwShape.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwStroke.cpp
  ${_tvg}/src/renderer/cpu_engine/tvgSwUtil.cpp)

# ThorVG replaces the global operator new and delete in tvgInitializer.cpp.
# In a static library, this replacement goes into every program that links
# dc_ui. It also does not replace the sized delete, which causes an ASan
# alloc-dealloc mismatch. We compile a copy of the file without these
# operators.
set(_tvg_init ${_tvg}/src/renderer/tvgInitializer.cpp)
file(READ ${_tvg_init} _tvg_init_text)
string(FIND "${_tvg_init_text}" "void* operator new(std::size_t size)" _tvg_new_pos)
if(_tvg_new_pos EQUAL -1)
  message(FATAL_ERROR "ThorVG: global operator new not found in tvgInitializer.cpp; check the patch.")
endif()
string(SUBSTRING "${_tvg_init_text}" 0 ${_tvg_new_pos} _tvg_init_text)
file(WRITE ${_tvg_config_dir}/tvgInitializer.cpp.in "${_tvg_init_text}")
configure_file(${_tvg_config_dir}/tvgInitializer.cpp.in ${_tvg_config_dir}/tvgInitializer.cpp COPYONLY)
list(REMOVE_ITEM _tvg_sources ${_tvg_init})
list(APPEND _tvg_sources ${_tvg_config_dir}/tvgInitializer.cpp)

add_library(dc_thorvg STATIC ${_tvg_sources} ${_tvg_cpu_sources})
add_library(deckcast::thorvg ALIAS dc_thorvg)
set_target_properties(dc_thorvg PROPERTIES CXX_STANDARD 14 CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(dc_thorvg PUBLIC TVG_STATIC PRIVATE TVG_BUILD)
if(WIN32)
  target_compile_definitions(dc_thorvg PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()
target_include_directories(dc_thorvg SYSTEM PUBLIC ${_tvg}/inc)
target_include_directories(dc_thorvg PRIVATE
  ${_tvg_config_dir}
  ${_tvg}/src/common
  ${_tvg}/src/renderer
  ${_tvg}/src/renderer/cpu_engine
  ${_tvg}/src/modules
  ${_tvg}/src/modules/raw
  ${_tvg}/src/modules/svg)
# Third-party code: no project warnings, and no -Werror.
if(MSVC)
  target_compile_options(dc_thorvg PRIVATE /W0 /utf-8)
else()
  target_compile_options(dc_thorvg PRIVATE -w -fno-math-errno)
endif()
target_link_libraries(dc_thorvg PRIVATE Threads::Threads)
