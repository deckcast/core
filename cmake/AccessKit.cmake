# SPDX-License-Identifier: GPL-3.0-or-later
# AccessKit (MIT or Apache-2.0): the accessibility adapters of dc_ui for UI Automation (Windows),
# NSAccessibility (macOS) and AT-SPI (Linux and the BSDs).
#
# AccessKit is written in Rust. Its C release has prebuilt static libraries for each platform, so the build
# does not need a Rust toolchain. This file downloads the release, checks its SHA-256 hash and makes the
# imported target deckcast::accesskit. When the release has no library for the target (for example Linux on
# ARM), dc_ui builds without the adapters and DC_UI_HAS_ACCESSKIT stays off.

option(DC_UI_ACCESSKIT "Connect the dc_ui accessibility tree to the screen readers of the system with AccessKit" ON)
set(DC_UI_HAS_ACCESSKIT OFF)
if(NOT DC_UI_ACCESSKIT)
  return()
endif()

set(_ak_version 0.24.0)
FetchContent_Declare(accesskit_c
  URL https://github.com/AccessKit/accesskit-c/releases/download/${_ak_version}/accesskit-c-${_ak_version}.zip
  URL_HASH SHA256=648da01c966ad94aef91d15b3af3ffb1f988c137368608b441e3ca4e949cc186
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
# The release is not a CMake project, so only populate it. CMake 3.30 warns about FetchContent_Populate
# without policy CMP0169 OLD.
if(POLICY CMP0169)
  cmake_policy(SET CMP0169 OLD)
endif()
FetchContent_GetProperties(accesskit_c)
if(NOT accesskit_c_POPULATED)
  FetchContent_Populate(accesskit_c)
endif()

# accesskit.cmake of the release gives ACCESSKIT_INCLUDE_DIR and the library folder for the target.
include(${accesskit_c_SOURCE_DIR}/accesskit.cmake)
# With Ninja on Windows, CMAKE_SYSTEM_PROCESSOR is the host CPU, so a 32-bit x86 build gets the x86_64 folder.
# The pointer size gives the correct folder.
if(WIN32 AND NOT CMAKE_VS_PLATFORM_NAME AND CMAKE_SIZEOF_VOID_P EQUAL 4)
  string(REGEX REPLACE "/x86_64/" "/x86/" ACCESSKIT_LIBRARIES_DIR "${ACCESSKIT_LIBRARIES_DIR}/")
  string(REGEX REPLACE "/$" "" ACCESSKIT_LIBRARIES_DIR "${ACCESSKIT_LIBRARIES_DIR}")
endif()
if(WIN32 AND NOT MSVC)
  set(_ak_static "${ACCESSKIT_LIBRARIES_DIR}/static/libaccesskit.a")
elseif(WIN32)
  set(_ak_static "${ACCESSKIT_LIBRARIES_DIR}/static/accesskit.lib")
else()
  set(_ak_static "${ACCESSKIT_LIBRARIES_DIR}/static/libaccesskit.a")
endif()
if(NOT EXISTS "${_ak_static}")
  message(STATUS "AccessKit ${_ak_version} has no library for this target (${ACCESSKIT_LIBRARIES_DIR}). "
                 "dc_ui builds without the accessibility adapters.")
  return()
endif()

add_library(dc_accesskit STATIC IMPORTED GLOBAL)
set_target_properties(dc_accesskit PROPERTIES
  IMPORTED_LOCATION "${_ak_static}"
  INTERFACE_INCLUDE_DIRECTORIES "${ACCESSKIT_INCLUDE_DIR}")
# The system libraries that the Rust code of AccessKit uses, as in accesskit-config.cmake of the release.
if(APPLE)
  set_property(TARGET dc_accesskit PROPERTY INTERFACE_LINK_LIBRARIES
    "-framework AppKit" "-framework Foundation" "-framework CoreFoundation" objc)
elseif(WIN32)
  set_property(TARGET dc_accesskit PROPERTY INTERFACE_LINK_LIBRARIES
    bcrypt ntdll propsys synchronization runtimeobject uiautomationcore userenv ws2_32)
else()
  find_package(Threads REQUIRED)
  set_property(TARGET dc_accesskit PROPERTY INTERFACE_LINK_LIBRARIES Threads::Threads m ${CMAKE_DL_LIBS})
endif()
add_library(deckcast::accesskit ALIAS dc_accesskit)
set(DC_UI_HAS_ACCESSKIT ON)
# The About box of each program lists AccessKit with its licences. See cmake/About.cmake.
dc_about_add_component(NAME accesskit-c VERSION ${_ak_version} LICENSE "MIT OR Apache-2.0"
                       HOMEPAGE https://accesskit.dev
                       LICENSE_FILE "${accesskit_c_SOURCE_DIR}/LICENSE-MIT" "${accesskit_c_SOURCE_DIR}/LICENSE-APACHE"
                                    "${accesskit_c_SOURCE_DIR}/LICENSE.chromium")
message(STATUS "dc_ui accessibility: AccessKit ${_ak_version} (${_ak_static})")
