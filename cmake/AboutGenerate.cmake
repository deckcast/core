# SPDX-License-Identifier: GPL-3.0-or-later
# Writes the C++ source file of the About data of a program. About.cmake runs it at build time:
#   cmake -DMANIFEST=<manifest.cmake> -DOUTPUT=<file.cpp> -P AboutGenerate.cmake
# The manifest sets the fields of the program and C<i>_NAME, C<i>_VERSION, C<i>_LICENSE, C<i>_HOMEPAGE, C<i>_KIND
# and C<i>_FILE for each component. Each licence file becomes an array of bytes, because MSVC does not accept a
# string literal that is longer than 64 KiB.

include("${MANIFEST}")

# Gives a value as a C++ string literal.
function(_dc_quote out value)
  string(REPLACE "\\" "\\\\" value "${value}")
  string(REPLACE "\"" "\\\"" value "${value}")
  string(REPLACE "\n" "\\n" value "${value}")
  string(REPLACE "\r" "" value "${value}")
  set(${out} "\"${value}\"" PARENT_SCOPE)
endfunction()

# Adds an array with the bytes of one or more files to the variable "arrays", and sets out to a std::string_view
# expression. Two line breaks separate the files. Missing or empty files give an empty view.
function(_dc_embed out symbol files)
  set(hex "")
  foreach(file IN LISTS files)
    if(NOT EXISTS "${file}")
      continue()
    endif()
    file(READ "${file}" part HEX)
    if(part STREQUAL "")
      continue()
    endif()
    if(NOT hex STREQUAL "")
      string(APPEND hex "0a0a")
    endif()
    string(APPEND hex "${part}")
  endforeach()
  string(LENGTH "${hex}" hex_length)
  if(hex_length EQUAL 0)
    set(${out} "std::string_view{}" PARENT_SCOPE)
    return()
  endif()
  math(EXPR size "${hex_length} / 2")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
  string(REGEX REPLACE "((0x..,){32})" "\\1\n" bytes "${bytes}")
  set(arrays "${arrays}const unsigned char ${symbol}[] = {\n${bytes}\n};\n" PARENT_SCOPE)
  set(${out} "std::string_view(reinterpret_cast<const char*>(${symbol}), ${size})" PARENT_SCOPE)
endfunction()

set(arrays "")
_dc_embed(license_view license_text "${LICENSE_FILE}")
_dc_embed(core_license_view core_license_text "${CORE_LICENSE_FILE}")

set(components "")
if(COMPONENT_COUNT GREATER 0)
  math(EXPR last "${COMPONENT_COUNT} - 1")
  foreach(i RANGE ${last})
    _dc_embed(notice_view "notice_${i}" "${C${i}_FILE}")
    foreach(field NAME VERSION LICENSE HOMEPAGE KIND)
      _dc_quote(q_${field} "${C${i}_${field}}")
    endforeach()
    string(APPEND components
      "    info.components.push_back({${q_NAME}, ${q_VERSION}, ${q_LICENSE}, ${q_HOMEPAGE}, ${q_KIND}, ${notice_view}});\n")
  endforeach()
endif()

foreach(field PRODUCT VERSION BUILD CORE_VERSION CORE_BUILD DESCRIPTION AUTHORS REPOSITORY LICENSE CORE_LICENSE)
  _dc_quote(q_${field} "${${field}}")
endforeach()

# The function name can have a namespace: "ripper::app::about_info" becomes "namespace ripper::app {" and
# "about_info".
string(REGEX MATCH "^(.*)::([A-Za-z_][A-Za-z0-9_]*)$" qualified "${FUNCTION}")
if(qualified)
  set(open_ns "namespace ${CMAKE_MATCH_1} {\n")
  set(close_ns "}  // namespace ${CMAKE_MATCH_1}\n")
  set(function_name "${CMAKE_MATCH_2}")
else()
  set(open_ns "")
  set(close_ns "")
  set(function_name "${FUNCTION}")
endif()

string(CONCAT text "// Made by cmake/AboutGenerate.cmake. Do not edit.\n"
         "#include <deckcast/base/about.hpp>\n\n"
         "#include <string_view>\n\n"
         "namespace {\n${arrays}}  // namespace\n\n"
         "${open_ns}\n"
         "/// Gives the About data of the program, made at build time.\n"
         "dc::AboutInfo ${function_name}();\n\n"
         "/// Gives the About data of the program, made at build time.\n"
         "dc::AboutInfo ${function_name}() {\n"
         "    dc::AboutInfo info;\n"
         "    info.product = ${q_PRODUCT};\n"
         "    info.version = ${q_VERSION};\n"
         "    info.build = ${q_BUILD};\n"
         "    info.description = ${q_DESCRIPTION};\n"
         "    info.core_version = ${q_CORE_VERSION};\n"
         "    info.core_build = ${q_CORE_BUILD};\n"
         "    info.authors = ${q_AUTHORS};\n"
         "    info.first_year = ${FIRST_YEAR};\n"
         "    info.repository = ${q_REPOSITORY};\n"
         "    info.license = ${q_LICENSE};\n"
         "    info.license_text = ${license_view};\n"
         "    info.core_license = ${q_CORE_LICENSE};\n"
         "    info.core_license_text = ${core_license_view};\n"
         "    info.components.reserve(${COMPONENT_COUNT});\n"
         "${components}"
         "    return info;\n"
         "}\n\n"
         "${close_ns}")
file(WRITE "${OUTPUT}" "${text}")
