# SPDX-License-Identifier: GPL-3.0-or-later
# Connects a program to the file types that it opens, on all systems. See docs/file-types.md.
#
# dc_add_file_types(<target> FILE <types.json> FUNCTION <qualified name> PRODUCT <product> [DISPLAY_NAME <text>]
#                   [COMMENT <text>] [CATEGORIES <list>] [COMPONENT <component>] [MULTIPLE] [CONSOLE])
#   FILE is the list of the types. It is the only place where a program names them.
#   - All systems: adds a C++ source file with the function "dc::FileTypeSet <FUNCTION>()". Declare it in a header of
#     the program. install_file_types() of dc_base registers the types with it when the program runs.
#   - macOS: writes the types into the Info.plist of the app bundle.
#   - Linux and the BSDs: writes the MIME types into the .desktop file of dc_add_app_icon, and installs a
#     shared-mime-info file with the types that the system does not know.
#   Give PRODUCT, DISPLAY_NAME, COMMENT, CATEGORIES and COMPONENT as for dc_add_app_icon. MULTIPLE is for a program that
#   opens all selected files in one window. CONSOLE is for command-line programs and tests: they get only the function.

# Gives a member of a JSON object, or the default when it is not there.
function(_dc_json_get out json default)
  string(JSON value ERROR_VARIABLE error GET "${json}" ${ARGN})
  if(error)
    set(value "${default}")
  endif()
  set(${out} "${value}" PARENT_SCOPE)
endfunction()

# Gives the texts of a JSON array as a list. A member that is not there gives an empty list.
function(_dc_json_list out json)
  set(values "")
  string(JSON count ERROR_VARIABLE error LENGTH "${json}" ${ARGN})
  if(NOT error AND count GREATER 0)
    math(EXPR last "${count} - 1")
    foreach(i RANGE ${last})
      string(JSON value GET "${json}" ${ARGN} ${i})
      list(APPEND values "${value}")
    endforeach()
  endif()
  set(${out} "${values}" PARENT_SCOPE)
endfunction()

# Gives a text with the XML escapes.
function(_dc_xml_escape out text)
  string(REPLACE "&" "&amp;" text "${text}")
  string(REPLACE "<" "&lt;" text "${text}")
  string(REPLACE ">" "&gt;" text "${text}")
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# Gives texts as a C++ list of raw strings, for example {R"dc(a)dc", R"dc(b)dc"}. The prefix goes before each text.
function(_dc_cpp_list out prefix)
  set(items "")
  foreach(value IN LISTS ARGN)
    string(APPEND items "R\"dc(${prefix}${value})dc\", ")
  endforeach()
  set(${out} "{${items}}" PARENT_SCOPE)
endfunction()

# Gives the shared-mime-info element of a type.
function(_dc_mime_xml out name mime parent)
  _dc_xml_escape(name "${name}")
  set(xml "  <mime-type type=\"${mime}\">\n    <comment>${name}</comment>\n")
  if(parent)
    string(APPEND xml "    <sub-class-of type=\"${parent}\"/>\n")
  endif()
  foreach(extension IN LISTS ARGN)
    string(APPEND xml "    <glob pattern=\"*.${extension}\"/>\n")
  endforeach()
  set(${out} "${xml}  </mime-type>\n" PARENT_SCOPE)
endfunction()

# Adds the types to the Info.plist of an app bundle: the standard file of CMake with the entries before its end.
function(_dc_add_plist_types target entries)
  set(plist "${CMAKE_CURRENT_BINARY_DIR}/${target}_Info.plist.in")
  file(READ "${CMAKE_ROOT}/Modules/MacOSXBundleInfo.plist.in" content)
  string(FIND "${content}" "</dict>" end REVERSE)
  string(SUBSTRING "${content}" 0 ${end} head)
  string(SUBSTRING "${content}" ${end} -1 tail)
  file(WRITE "${plist}.new" "${head}${entries}${tail}")
  file(COPY_FILE "${plist}.new" "${plist}" ONLY_IF_DIFFERENT)
  set_target_properties(${target} PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${plist}")
endfunction()

# Connects the file types to a target. See the top of this file.
function(dc_add_file_types target)
  cmake_parse_arguments(ARG "CONSOLE;MULTIPLE" "FILE;FUNCTION;PRODUCT;DISPLAY_NAME;COMMENT;COMPONENT" "CATEGORIES"
                        ${ARGN})
  foreach(required FILE FUNCTION PRODUCT)
    if(NOT ARG_${required})
      message(FATAL_ERROR "dc_add_file_types(${target}): ${required} is necessary.")
    endif()
  endforeach()
  dc_product_names("${ARG_PRODUCT}" product name title)
  if(NOT ARG_DISPLAY_NAME)
    set(ARG_DISPLAY_NAME "${title}")
  endif()
  if(NOT ARG_CATEGORIES)
    set(ARG_CATEGORIES AudioVideo Audio)
  endif()
  get_filename_component(file "${ARG_FILE}" ABSOLUTE)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
  file(READ "${file}" json)
  string(JSON count LENGTH "${json}" types)
  math(EXPR last "${count} - 1")

  set(cpp "")
  set(all_mimes "")
  set(all_extensions "")
  set(mime_xml "")
  set(documents "")
  set(exported "")
  foreach(i RANGE ${last})
    string(JSON type GET "${json}" types ${i})
    string(JSON id GET "${type}" id)
    string(JSON label GET "${type}" name)
    string(JSON role GET "${type}" role)
    _dc_json_list(extensions "${type}" extensions)
    _dc_json_list(mimes "${type}" mime)
    _dc_json_get(declare "${type}" OFF declare)
    _dc_json_get(parent "${type}" "" parent)
    if(NOT id MATCHES "^[a-z][a-z0-9-]*$")
      message(FATAL_ERROR "${file}: the id \"${id}\" must have only lower-case letters, digits and hyphens.")
    endif()
    if(NOT role MATCHES "^(owner|preferred|alternate)$")
      message(FATAL_ERROR "${file}: the role of ${id} must be owner, preferred or alternate.")
    endif()
    if(NOT extensions)
      message(FATAL_ERROR "${file}: ${id} has no extensions.")
    endif()
    foreach(extension IN LISTS extensions)
      if(NOT extension MATCHES "^[a-z0-9]+$")
        message(FATAL_ERROR "${file}: the extension \"${extension}\" of ${id} must have only lower-case letters and "
                            "digits, with no dot.")
      endif()
      if(extension IN_LIST all_extensions)
        message(FATAL_ERROR "${file}: the extension ${extension} is there two times.")
      endif()
      list(APPEND all_extensions "${extension}")
    endforeach()
    set(xml "")
    if(declare)
      list(LENGTH mimes mime_count)
      if(NOT mime_count EQUAL 1)
        message(FATAL_ERROR "${file}: ${id} declares its MIME type, so it must have one.")
      endif()
      _dc_mime_xml(xml "${label}" "${mimes}" "${parent}" ${extensions})
    endif()
    list(APPEND all_mimes ${mimes})
    string(APPEND mime_xml "${xml}")

    _dc_cpp_list(cpp_extensions "." ${extensions})
    _dc_cpp_list(cpp_mimes "" ${mimes})
    string(APPEND cpp "    set.types.push_back({R\"dc(${id})dc\", R\"dc(${label})dc\", ${cpp_extensions},\n"
                      "                         ${cpp_mimes}, R\"dc(${xml})dc\", dc::FileTypeRole::${role}});\n")

    # macOS. The project files of the program get a type identifier. The other types use the extensions, because
    # the program does not own them.
    _dc_xml_escape(plist_label "${label}")
    set(plist_extensions "")
    foreach(extension IN LISTS extensions)
      string(APPEND plist_extensions "<string>${extension}</string>")
    endforeach()
    if(role STREQUAL "owner")
      set(uti "io.github.deckcast.${product}.${id}")
      set(rank Owner)
      set(claim "<key>LSItemContentTypes</key><array><string>${uti}</string></array>")
      set(conforms "public.data")
      if(parent STREQUAL "application/json")
        set(conforms "public.json")
      endif()
      string(APPEND exported
        "\t\t<dict>\n\t\t\t<key>UTTypeIdentifier</key><string>${uti}</string>\n"
        "\t\t\t<key>UTTypeDescription</key><string>${plist_label}</string>\n"
        "\t\t\t<key>UTTypeConformsTo</key><array><string>${conforms}</string></array>\n"
        "\t\t\t<key>UTTypeIconFile</key><string>${name}.icns</string>\n"
        "\t\t\t<key>UTTypeTagSpecification</key><dict><key>public.filename-extension</key>"
        "<array>${plist_extensions}</array></dict>\n\t\t</dict>\n")
    else()
      set(rank Alternate)
      if(role STREQUAL "preferred")
        set(rank Default)
      endif()
      set(claim "<key>CFBundleTypeExtensions</key><array>${plist_extensions}</array>")
    endif()
    string(APPEND documents
      "\t\t<dict>\n\t\t\t<key>CFBundleTypeName</key><string>${plist_label}</string>\n"
      "\t\t\t<key>CFBundleTypeRole</key><string>Editor</string>\n"
      "\t\t\t<key>LSHandlerRank</key><string>${rank}</string>\n"
      "\t\t\t${claim}\n\t\t</dict>\n")
  endforeach()

  # The C++ source. The function name can have a namespace.
  string(REGEX MATCH "^(.*)::([A-Za-z_][A-Za-z0-9_]*)$" qualified "${ARG_FUNCTION}")
  if(NOT qualified)
    message(FATAL_ERROR "dc_add_file_types(${target}): FUNCTION must have a namespace.")
  endif()
  set(namespace "${CMAKE_MATCH_1}")
  set(function_name "${CMAKE_MATCH_2}")
  _dc_cpp_list(cpp_categories "" ${ARG_CATEGORIES})
  set(cpp_multiple false)
  if(ARG_MULTIPLE)
    set(cpp_multiple true)
  endif()
  set(source "${CMAKE_CURRENT_BINARY_DIR}/${target}_file_types.cpp")
  string(CONCAT content
    "// Made by dc_add_file_types. Do not edit.\n#include <deckcast/base/file_types.hpp>\n\n"
    "namespace ${namespace} {\n\ndc::FileTypeSet ${function_name}();\n\n"
    "/// Gives the file types of ${ARG_DISPLAY_NAME}.\ndc::FileTypeSet ${function_name}() {\n    dc::FileTypeSet set;\n"
    "    set.program = R\"dc(${name})dc\";\n    set.title = R\"dc(${ARG_DISPLAY_NAME})dc\";\n"
    "    set.description = R\"dc(${ARG_COMMENT})dc\";\n    set.categories = ${cpp_categories};\n"
    "    set.multiple = ${cpp_multiple};\n    set.types.reserve(${count});\n${cpp}    return set;\n}\n\n"
    "}  // namespace ${namespace}\n")
  file(CONFIGURE OUTPUT "${source}" CONTENT "@content@" @ONLY)
  target_sources(${target} PRIVATE "${source}")

  if(ARG_CONSOLE)
    return()
  endif()
  if(APPLE)
    set(entries "\t<key>CFBundleDocumentTypes</key>\n\t<array>\n${documents}\t</array>\n")
    if(exported)
      string(APPEND entries "\t<key>UTExportedTypeDeclarations</key>\n\t<array>\n${exported}\t</array>\n")
    endif()
    _dc_add_plist_types(${target} "${entries}")
  elseif(NOT WIN32)
    list(JOIN all_mimes ";" mime_line)
    set(field " %f")
    if(ARG_MULTIPLE)
      set(field " %F")
    endif()
    set_property(TARGET ${target} PROPERTY DC_DESKTOP_FILES "${field}")
    set_property(TARGET ${target} PROPERTY DC_DESKTOP_TYPES "MimeType=${mime_line};\n")
    if(mime_xml)
      set(package "${CMAKE_CURRENT_BINARY_DIR}/${name}.xml")
      set(content "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n")
      string(APPEND content "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
                            "${mime_xml}</mime-info>\n")
      file(CONFIGURE OUTPUT "${package}" CONTENT "@content@" @ONLY)
      set(component "")
      if(ARG_COMPONENT)
        set(component COMPONENT ${ARG_COMPONENT})
      endif()
      include(GNUInstallDirs)
      install(FILES "${package}" DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages" ${component})
    endif()
  endif()
endfunction()
