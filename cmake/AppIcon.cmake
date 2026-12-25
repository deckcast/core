# SPDX-License-Identifier: GPL-3.0-or-later
# Puts the app icon into a program on all systems. See docs/app-icons.md.
#
# dc_add_app_icon(<target> PRODUCT <product> [DISPLAY_NAME <text>] [COMMENT <text>] [CATEGORIES <list>]
#                 [VERSION <version>] [COMPONENT <component>] [CONSOLE])
#   <product> is "deckcast" or a product name such as "air". The icon files are in
#   resources/app-icons/deckcast-<product> of core.
#   - Windows: adds a resource file with the .ico file as icon 1. Explorer, the taskbar and the window use it.
#   - macOS: makes the target an app bundle with the .icns file in Contents/Resources.
#   - Linux and the BSDs: writes <name>.desktop and installs it into share/applications, and installs the hicolor PNG
#     files into share/icons. <name> is "deckcast-<product>"; the window system finds the icon with it.
#   CONSOLE is for command-line programs: they get the Windows icon only, because they have no bundle and no menu
#   entry. DISPLAY_NAME is the name in menus (default "DeckCast <Product>"). COMMENT is the tooltip of the menu entry.
#   CATEGORIES is the list of freedesktop menu categories (default "AudioVideo;Audio"). COMPONENT is the install
#   component of the Linux files.

# A program adds core with add_subdirectory, so the normal variables of core are not visible where the program calls
# dc_add_app_icon. The folder is in the cache for that reason.
get_filename_component(_dc_app_icon_dir "${CMAKE_CURRENT_LIST_DIR}/../resources/app-icons" ABSOLUTE)
set(DC_APP_ICON_DIR "${_dc_app_icon_dir}" CACHE INTERNAL "The app icon files of the DeckCast programs")

# Gives the names of a product: the product in lower case, the name of its files and program such as "deckcast-air", and
# the title such as "DeckCast Air". <product> is "deckcast" or a product name.
function(dc_product_names product out_product out_name out_title)
  string(TOLOWER "${product}" product)
  if(product STREQUAL "deckcast")
    set(name "deckcast")
    set(title "DeckCast")
  else()
    set(name "deckcast-${product}")
    string(SUBSTRING "${product}" 0 1 first)
    string(SUBSTRING "${product}" 1 -1 rest)
    string(TOUPPER "${first}" first)
    set(title "DeckCast ${first}${rest}")
  endif()
  set(${out_product} "${product}" PARENT_SCOPE)
  set(${out_name} "${name}" PARENT_SCOPE)
  set(${out_title} "${title}" PARENT_SCOPE)
endfunction()

# Adds the app icon to a target. See the top of this file.
function(dc_add_app_icon target)
  cmake_parse_arguments(ARG "CONSOLE" "PRODUCT;DISPLAY_NAME;COMMENT;VERSION;COMPONENT" "CATEGORIES" ${ARGN})
  if(NOT ARG_PRODUCT)
    message(FATAL_ERROR "dc_add_app_icon(${target}): PRODUCT is necessary.")
  endif()
  dc_product_names("${ARG_PRODUCT}" product name title)
  set(icons "${DC_APP_ICON_DIR}/${name}")
  if(NOT EXISTS "${icons}/${name}.ico")
    message(FATAL_ERROR "dc_add_app_icon(${target}): no icon files in ${icons}. "
                        "Build the target dc_update_app_icons of core.")
  endif()
  if(NOT ARG_DISPLAY_NAME)
    set(ARG_DISPLAY_NAME "${title}")
  endif()
  if(NOT ARG_CATEGORIES)
    set(ARG_CATEGORIES AudioVideo Audio)
  endif()
  set(component "")
  if(ARG_COMPONENT)
    set(component COMPONENT ${ARG_COMPONENT})
  endif()

  if(WIN32)
    # Icon 1 is the icon of the program file. dc_ui loads the same resource for the windows.
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/${target}_app_icon.rc")
    file(CONFIGURE OUTPUT "${rc}" CONTENT "// Made by dc_add_app_icon. Do not edit.\n1 ICON \"${icons}/${name}.ico\"\n")
    target_sources(${target} PRIVATE "${rc}")
    set_property(SOURCE "${rc}" TARGET_DIRECTORY ${target} APPEND PROPERTY OBJECT_DEPENDS "${icons}/${name}.ico")
  elseif(APPLE)
    if(NOT ARG_CONSOLE)
      set(icns "${icons}/${name}.icns")
      target_sources(${target} PRIVATE "${icns}")
      # Source file properties belong to a directory. The program can call this function in another directory than
      # the one of add_executable, thus the property goes to the directory of the target.
      set_source_files_properties("${icns}" TARGET_DIRECTORY ${target} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
      set_target_properties(${target} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "${ARG_DISPLAY_NAME}"
        MACOSX_BUNDLE_ICON_FILE "${name}.icns"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.deckcast.${product}")
      if(ARG_VERSION)
        set_target_properties(${target} PROPERTIES
          MACOSX_BUNDLE_SHORT_VERSION_STRING "${ARG_VERSION}"
          MACOSX_BUNDLE_BUNDLE_VERSION "${ARG_VERSION}")
      endif()
    endif()
  elseif(NOT ARG_CONSOLE)
    # dc_add_file_types sets DC_DESKTOP_FILES and DC_DESKTOP_TYPES, before or after this function.
    # The file name of the .desktop file, the icon name and the app id of the window are the same, so that the
    # desktop shows the icon on the window and in the task list.
    list(JOIN ARG_CATEGORIES ";" categories)
    set(desktop "${CMAKE_CURRENT_BINARY_DIR}/${name}.desktop")
    set(content "[Desktop Entry]\nType=Application\nName=${ARG_DISPLAY_NAME}\n")
    if(ARG_COMMENT)
      string(APPEND content "Comment=${ARG_COMMENT}\n")
    endif()
    string(APPEND content
      "Exec=$<TARGET_FILE_NAME:${target}>$<TARGET_PROPERTY:${target},DC_DESKTOP_FILES>\n"
      "Icon=${name}\n"
      "Terminal=false\n"
      "Categories=${categories};\n"
      "StartupWMClass=${name}\n"
      "$<TARGET_PROPERTY:${target},DC_DESKTOP_TYPES>")
    file(GENERATE OUTPUT "${desktop}" CONTENT "${content}")
    include(GNUInstallDirs)
    install(FILES "${desktop}" DESTINATION "${CMAKE_INSTALL_DATADIR}/applications" ${component})
    install(DIRECTORY "${icons}/hicolor" DESTINATION "${CMAKE_INSTALL_DATADIR}/icons" ${component})
  endif()
endfunction()
