# SPDX-License-Identifier: GPL-3.0-or-later
# Makes the data of the About box of a program at build time. See docs/about.md.
#
# dc_about_add_component(NAME <name> [VERSION <v>] LICENSE <spdx> [HOMEPAGE <url>] [LICENSE_FILE <files...>]
#                        [KIND library|font|data|model])
#   Adds a component that vcpkg does not install, for example a library that FetchContent downloads, a font or the
#   weights of a model. Core calls it for ThorVG, AccessKit, the Archivo font, and for ONNX Runtime and the stem
#   models when dc_stems is built (their notices are in notices/). A program can call it for its own parts. dc_add_about adds all components that were added before it runs.
#
# dc_add_about(<target> FUNCTION <qualified name> PRODUCT <name> VERSION <version> REPOSITORY <url>
#              LICENSE <spdx> LICENSE_FILE <file> [DESCRIPTION <text>] [AUTHORS <text>] [FIRST_YEAR <year>]
#              [CORE_LICENSE <spdx>] [CORE_LICENSE_FILE <file>] [EXCLUDE <ports...>]
#              [VCPKG_SHARE <folder>])
#   Adds a generated C++ source file to <target>. The file defines the function
#   "dc::AboutInfo <FUNCTION>()". Declare the function in a header of the program. The data has the licence text
#   of the program, and the version, the licence and the copyright file of each vcpkg package of the build. Test
#   and build tools (gtest, benchmark, pkgconf and the vcpkg-* helper ports) are not in the list. EXCLUDE removes
#   more ports. VCPKG_SHARE replaces the share folder of the vcpkg packages; the tests use it.

# A program adds core with add_subdirectory, so the normal variables of core are not visible where the program calls
# dc_add_about. These values are in the cache for that reason.
get_filename_component(_dc_about_core_dir "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(DC_ABOUT_CORE_DIR "${_dc_about_core_dir}" CACHE INTERNAL "The source folder of DeckCast core")
set(DC_ABOUT_GENERATOR "${_dc_about_core_dir}/cmake/AboutGenerate.cmake" CACHE INTERNAL "")
# The vcpkg ports that are not part of a program: test libraries and build tools.
set(DC_ABOUT_DEFAULT_EXCLUDE gtest benchmark pkgconf gperf CACHE INTERNAL "")

# Adds a component that vcpkg does not install. See the top of this file.
function(dc_about_add_component)
  cmake_parse_arguments(ARG "" "NAME;VERSION;LICENSE;HOMEPAGE;KIND" "LICENSE_FILE" ${ARGN})
  if(NOT ARG_NAME OR NOT ARG_LICENSE)
    message(FATAL_ERROR "dc_about_add_component: NAME and LICENSE are necessary.")
  endif()
  if(NOT ARG_KIND)
    set(ARG_KIND library)
  endif()
  # The name is the key. A second call with the same name replaces the first.
  get_property(names GLOBAL PROPERTY DC_ABOUT_EXTRA_NAMES)
  if(NOT ARG_NAME IN_LIST names)
    set_property(GLOBAL APPEND PROPERTY DC_ABOUT_EXTRA_NAMES "${ARG_NAME}")
  endif()
  foreach(field VERSION LICENSE HOMEPAGE LICENSE_FILE KIND)
    set_property(GLOBAL PROPERTY "DC_ABOUT_EXTRA_${ARG_NAME}_${field}" "${ARG_${field}}")
  endforeach()
endfunction()

# Adds "set(<name> [==[<value>]==])" to a variable that holds CMake code.
function(_dc_about_set out name value)
  set(${out} "${${out}}set(${name} [==[${value}]==])\n" PARENT_SCOPE)
endfunction()

# Reads the version, the licence and the web page of a vcpkg port from its vcpkg.spdx.json file.
function(_dc_about_read_spdx file out_version out_license out_homepage)
  file(READ "${file}" json)
  set(version "")
  set(license "")
  set(homepage "")
  string(JSON count ERROR_VARIABLE err LENGTH "${json}" packages)
  if(NOT err)
    math(EXPR last "${count} - 1")
    foreach(i RANGE ${last})
      string(JSON id ERROR_VARIABLE err GET "${json}" packages ${i} SPDXID)
      if(id STREQUAL "SPDXRef-port")
        string(JSON version ERROR_VARIABLE err GET "${json}" packages ${i} versionInfo)
        string(JSON license ERROR_VARIABLE err GET "${json}" packages ${i} licenseConcluded)
        string(JSON homepage ERROR_VARIABLE err GET "${json}" packages ${i} homepage)
        break()
      endif()
    endforeach()
  endif()
  # A port version, such as the "#2" of "1.3#2", is a change of the vcpkg recipe, not of the library.
  string(REGEX REPLACE "#[0-9]+$" "" version "${version}")
  foreach(var license homepage version)
    if("${${var}}" MATCHES "NOTFOUND$" OR "${${var}}" STREQUAL "NOASSERTION" OR "${${var}}" STREQUAL "NONE")
      set(${var} "")
    endif()
  endforeach()
  set(${out_version} "${version}" PARENT_SCOPE)
  set(${out_license} "${license}" PARENT_SCOPE)
  set(${out_homepage} "${homepage}" PARENT_SCOPE)
endfunction()

# Adds the components of the core libraries that are not vcpkg packages and are not added where they are
# downloaded: the inference engine and the model weights of dc_stems. Their notices are in notices/.
function(_dc_about_add_core_components)
  set(notices "${DC_ABOUT_CORE_DIR}/notices")
  if(TARGET dc_stems)
    # Dependencies.cmake sets the version in the scope of core, which the program cannot see. Read it from the file.
    set(onnx_version "")
    file(STRINGS "${DC_ABOUT_CORE_DIR}/cmake/Dependencies.cmake" line REGEX "set\\(DC_ONNXRUNTIME_VERSION ")
    if(line MATCHES "\"([^\"]+)\"")
      set(onnx_version "${CMAKE_MATCH_1}")
    endif()
    dc_about_add_component(NAME onnxruntime VERSION "${onnx_version}" LICENSE MIT
                           HOMEPAGE https://onnxruntime.ai LICENSE_FILE "${notices}/onnxruntime.txt")
    dc_about_add_component(NAME "HT-Demucs (htdemucs)" KIND model VERSION 4
                           LICENSE "Not stated (code: MIT)" HOMEPAGE https://github.com/facebookresearch/demucs
                           LICENSE_FILE "${notices}/htdemucs.txt")
    dc_about_add_component(NAME "UVR-MDX-NET-Inst_HQ_3" KIND model
                           LICENSE "Not stated (credit to UVR, code: MIT)"
                           HOMEPAGE https://github.com/Anjok07/ultimatevocalremovergui
                           LICENSE_FILE "${notices}/uvr-mdx-net.txt")
  endif()
endfunction()

# Adds the generated About data to a target. See the top of this file.
function(dc_add_about target)
  cmake_parse_arguments(ARG "" "FUNCTION;PRODUCT;VERSION;REPOSITORY;LICENSE;LICENSE_FILE;DESCRIPTION;AUTHORS;FIRST_YEAR;VCPKG_SHARE;CORE_LICENSE;CORE_LICENSE_FILE"
                        "EXCLUDE" ${ARGN})
  foreach(required FUNCTION PRODUCT VERSION REPOSITORY LICENSE LICENSE_FILE)
    if(NOT ARG_${required})
      message(FATAL_ERROR "dc_add_about(${target}): ${required} is necessary.")
    endif()
  endforeach()
  if(NOT ARG_AUTHORS)
    set(ARG_AUTHORS "the DeckCast authors")
  endif()
  if(NOT ARG_FIRST_YEAR)
    set(ARG_FIRST_YEAR 2026)
  endif()
  # The licence of core. A commercial build gives the commercial licence of core here.
  if(NOT ARG_CORE_LICENSE)
    set(ARG_CORE_LICENSE GPL-3.0-or-later)
  endif()
  if(NOT ARG_CORE_LICENSE_FILE)
    set(ARG_CORE_LICENSE_FILE "${DC_ABOUT_CORE_DIR}/LICENSE")
  endif()

  # The version of core comes from the project() call of core, and its revision from git.
  set(core_version "")
  file(STRINGS "${DC_ABOUT_CORE_DIR}/CMakeLists.txt" core_lines REGEX "^  VERSION [0-9]")
  if(core_lines MATCHES "VERSION ([0-9.]+)")
    set(core_version "${CMAKE_MATCH_1}")
  endif()
  set(exclude ${DC_ABOUT_DEFAULT_EXCLUDE} ${ARG_EXCLUDE})
  _dc_about_add_core_components()

  # The source revision, for the version line. It is set when CMake configures.
  set(build "")
  set(core_build "")
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --exclude "*"
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    OUTPUT_VARIABLE build OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --always --dirty --exclude "*"
                    WORKING_DIRECTORY "${DC_ABOUT_CORE_DIR}"
                    OUTPUT_VARIABLE core_build OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()

  set(manifest "# Made by cmake/About.cmake for ${target}. Do not edit.\n")
  _dc_about_set(manifest FUNCTION "${ARG_FUNCTION}")
  _dc_about_set(manifest PRODUCT "${ARG_PRODUCT}")
  _dc_about_set(manifest VERSION "${ARG_VERSION}")
  _dc_about_set(manifest BUILD "${build}")
  _dc_about_set(manifest DESCRIPTION "${ARG_DESCRIPTION}")
  _dc_about_set(manifest CORE_VERSION "${core_version}")
  _dc_about_set(manifest CORE_BUILD "${core_build}")
  _dc_about_set(manifest AUTHORS "${ARG_AUTHORS}")
  _dc_about_set(manifest FIRST_YEAR "${ARG_FIRST_YEAR}")
  _dc_about_set(manifest REPOSITORY "${ARG_REPOSITORY}")
  _dc_about_set(manifest LICENSE "${ARG_LICENSE}")
  _dc_about_set(manifest LICENSE_FILE "${ARG_LICENSE_FILE}")
  _dc_about_set(manifest CORE_LICENSE "${ARG_CORE_LICENSE}")
  _dc_about_set(manifest CORE_LICENSE_FILE "${ARG_CORE_LICENSE_FILE}")
  set(depends "${ARG_LICENSE_FILE}" "${ARG_CORE_LICENSE_FILE}")
  set(names "")

  # The vcpkg packages. vcpkg installs them when CMake configures, so the list is known now.
  set(share "${ARG_VCPKG_SHARE}")
  if(NOT share AND DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(share "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
  endif()
  if(share AND IS_DIRECTORY "${share}")
    file(GLOB spdx_files "${share}/*/vcpkg.spdx.json")
    foreach(spdx IN LISTS spdx_files)
      get_filename_component(dir "${spdx}" DIRECTORY)
      get_filename_component(port "${dir}" NAME)
      if(port IN_LIST exclude OR port MATCHES "^vcpkg-")
        continue()
      endif()
      _dc_about_read_spdx("${spdx}" version license homepage)
      set(notice "")
      if(EXISTS "${dir}/copyright")
        set(notice "${dir}/copyright")
        list(APPEND depends "${notice}")
      endif()
      list(APPEND names "${port}")
      string(MAKE_C_IDENTIFIER "${port}" key)
      set(c_${key}_VERSION "${version}")
      set(c_${key}_LICENSE "${license}")
      set(c_${key}_HOMEPAGE "${homepage}")
      set(c_${key}_FILE "${notice}")
      set(c_${key}_KIND library)
    endforeach()
  else()
    message(STATUS "dc_add_about(${target}): no vcpkg packages. The About box lists only the components that "
                   "dc_about_add_component added.")
  endif()

  # The components that vcpkg does not install. One with the name of a vcpkg port replaces the port.
  get_property(extras GLOBAL PROPERTY DC_ABOUT_EXTRA_NAMES)
  foreach(name IN LISTS extras)
    if(name IN_LIST exclude)
      continue()
    endif()
    if(NOT name IN_LIST names)
      list(APPEND names "${name}")
    endif()
    string(MAKE_C_IDENTIFIER "${name}" key)
    foreach(field VERSION LICENSE HOMEPAGE KIND)
      get_property(c_${key}_${field} GLOBAL PROPERTY "DC_ABOUT_EXTRA_${name}_${field}")
    endforeach()
    get_property(c_${key}_FILE GLOBAL PROPERTY "DC_ABOUT_EXTRA_${name}_LICENSE_FILE")
    list(APPEND depends ${c_${key}_FILE})
  endforeach()

  # Sort by name, without case, so that the list is the same on all systems.
  set(keyed "")
  foreach(name IN LISTS names)
    string(TOLOWER "${name}" key)
    list(APPEND keyed "${key}|${name}")
  endforeach()
  list(SORT keyed)
  set(index 0)
  foreach(item IN LISTS keyed)
    string(REGEX REPLACE "^[^|]*\\|" "" name "${item}")
    string(MAKE_C_IDENTIFIER "${name}" key)
    _dc_about_set(manifest "C${index}_NAME" "${name}")
    foreach(field VERSION LICENSE HOMEPAGE KIND FILE)
      _dc_about_set(manifest "C${index}_${field}" "${c_${key}_${field}}")
    endforeach()
    math(EXPR index "${index} + 1")
  endforeach()
  _dc_about_set(manifest COMPONENT_COUNT "${index}")

  # The manifest changes only when the data changes, so that the source is not made again for no reason.
  set(dir "${CMAKE_CURRENT_BINARY_DIR}/${target}_about")
  file(WRITE "${dir}/manifest.cmake.new" "${manifest}")
  configure_file("${dir}/manifest.cmake.new" "${dir}/manifest.cmake" COPYONLY)
  set(output "${dir}/about_data.cpp")
  add_custom_command(
    OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" "-DMANIFEST=${dir}/manifest.cmake" "-DOUTPUT=${output}" -P "${DC_ABOUT_GENERATOR}"
    DEPENDS "${dir}/manifest.cmake" "${DC_ABOUT_GENERATOR}" ${depends}
    COMMENT "Making the About data of ${target}"
    VERBATIM)
  # A custom command only runs for targets in the same directory. The program can be in another directory, so a
  # custom target in this directory runs the command, and the source is marked as made in the directory of the program.
  add_custom_target(${target}_about DEPENDS "${output}")
  add_dependencies(${target} ${target}_about)
  set_source_files_properties("${output}" TARGET_DIRECTORY ${target} PROPERTIES GENERATED TRUE)
  target_sources(${target} PRIVATE "${output}")
  if(TARGET deckcast::base)
    target_link_libraries(${target} PRIVATE deckcast::base)
  endif()
endfunction()
