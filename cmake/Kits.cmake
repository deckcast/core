# SPDX-License-Identifier: GPL-3.0-or-later
# The kits of core, and the rules for which kit may use which. A kit is a group of libraries. This
# file is the only place that has the rules: the configure step uses them for the links between
# libraries (dc_check_kit_links), and CI uses them for the #include lines (cmake/CheckKits.cmake).
# See docs/kits.md.

# For each kit <kit>:
#   _dc_kit_<kit>          The libraries with no window code. Names without a target are planned.
#   _dc_kit_<kit>_screens  The screen libraries. They can also use the GUI kit and the visuals kit.
#   _dc_kit_<kit>_uses     The kits that the libraries can use. "lib:<name>" permits only one library.
set(_dc_kits base media audio control library storage connection disc broadcast venue gui visuals)

set(_dc_kit_base base formats net db testing)
set(_dc_kit_base_uses "")

set(_dc_kit_media media tags ndi stream)
set(_dc_kit_media_uses base)

set(_dc_kit_audio dsp fx audio analysis stems)
set(_dc_kit_audio_uses base media)

set(_dc_kit_control control obs)
set(_dc_kit_control_screens control_ui)
set(_dc_kit_control_uses base)

set(_dc_kit_library library exchange)
set(_dc_kit_library_screens library_ui)
set(_dc_kit_library_uses base media)

set(_dc_kit_connection server client)
set(_dc_kit_connection_uses base)

set(_dc_kit_storage assets object backup)
set(_dc_kit_storage_uses base connection)

set(_dc_kit_disc fs cd dvd vcd sacd minidisc analog mastering fs_jobs disc_jobs)
set(_dc_kit_disc_screens disc_ui)
set(_dc_kit_disc_uses base media audio)

set(_dc_kit_broadcast broadcast)
set(_dc_kit_broadcast_screens broadcast_ui)
set(_dc_kit_broadcast_uses base media audio control library storage connection)

set(_dc_kit_venue venue venue_screens venue_web)
set(_dc_kit_venue_screens venue_ui)
set(_dc_kit_venue_uses base media audio control library storage connection)

set(_dc_kit_gui ui app)
set(_dc_kit_gui_uses lib:base)

set(_dc_kit_visuals visual)
set(_dc_kit_visuals_uses base media audio control gui)

# dc_kit_of(<library> <out_kit> <out_is_screen>)
# Gives the kit of a library, and TRUE when it is a screen library. The kit is empty when the
# library is in no kit.
function(dc_kit_of library out_kit out_is_screen)
  set(${out_kit} "" PARENT_SCOPE)
  set(${out_is_screen} FALSE PARENT_SCOPE)
  foreach(kit IN LISTS _dc_kits)
    if(library IN_LIST _dc_kit_${kit})
      set(${out_kit} ${kit} PARENT_SCOPE)
      return()
    elseif(library IN_LIST _dc_kit_${kit}_screens)
      set(${out_kit} ${kit} PARENT_SCOPE)
      set(${out_is_screen} TRUE PARENT_SCOPE)
      return()
    endif()
  endforeach()
endfunction()

# dc_kit_error(<library> <used> <out_error>)
# Gives the reason why <library> must not use the library <used>, or an empty text when it can.
function(dc_kit_error library used out_error)
  set(${out_error} "" PARENT_SCOPE)
  if(library STREQUAL used)
    return()
  endif()
  dc_kit_of(${library} kit is_screen)
  dc_kit_of(${used} used_kit used_is_screen)
  foreach(name IN ITEMS ${library} ${used})
    dc_kit_of(${name} name_kit name_is_screen)
    if(NOT name_kit)
      set(${out_error} "dc_${name} is in no kit. Add it to cmake/Kits.cmake." PARENT_SCOPE)
      return()
    endif()
  endforeach()

  set(permitted ${_dc_kit_${kit}_uses})
  if(is_screen)
    list(APPEND permitted gui visuals)
  endif()
  if(used_is_screen)
    # Only a screen library of the same kit can use a screen library.
    if(is_screen AND kit STREQUAL used_kit)
      return()
    endif()
  elseif(kit STREQUAL used_kit OR used_kit IN_LIST permitted OR "lib:${used}" IN_LIST permitted)
    return()
  endif()
  set(${out_error} "dc_${library} (${kit} kit) must not use dc_${used} (${used_kit} kit). See docs/kits.md."
      PARENT_SCOPE)
endfunction()

# dc_check_kit_links()
# Stops the configure step when a library of dc_add_library() links to a library that its kit must
# not use. It reads the links of the targets, thus it includes the optional links. Call it after all
# the libraries are added. The links of tests and benchmarks are not checked.
function(dc_check_kit_links)
  get_property(libraries GLOBAL PROPERTY DC_CORE_LIBRARIES)
  set(errors "")
  foreach(library IN LISTS libraries)
    # A library that uses no other library also needs a kit.
    dc_kit_error(${library} base error)
    if(error)
      list(APPEND errors "${error}")
      continue()
    endif()
    set(links "")
    foreach(property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(values dc_${library} ${property})
      if(values)
        list(APPEND links ${values})
      endif()
    endforeach()
    list(REMOVE_DUPLICATES links)
    foreach(link IN LISTS links)
      if(link MATCHES "(deckcast::|dc_)([a-z0-9_]+)")
        set(used ${CMAKE_MATCH_2})
        # Third-party libraries also have deckcast:: names. They are not in the list.
        if(used IN_LIST libraries)
          dc_kit_error(${library} ${used} error)
          list(APPEND errors ${error})
        endif()
      endif()
    endforeach()
  endforeach()
  if(errors)
    list(REMOVE_DUPLICATES errors)
    list(JOIN errors "\n  " text)
    message(FATAL_ERROR "The links between the libraries break the kit rules:\n  ${text}")
  endif()
endfunction()

# dc_check_kit_includes(<root> <out_errors>)
# Reads the #include lines of the headers and sources below <root>/libs and gives a list of the lines
# that break the kit rules. It finds a header that a library gets through a different library.
function(dc_check_kit_includes root out_errors)
  set(errors "")
  file(GLOB folders RELATIVE ${root}/libs ${root}/libs/*)
  foreach(library IN LISTS folders)
    file(GLOB_RECURSE files RELATIVE ${root}
         ${root}/libs/${library}/include/*.h ${root}/libs/${library}/include/*.hpp
         ${root}/libs/${library}/src/*.h ${root}/libs/${library}/src/*.hpp
         ${root}/libs/${library}/src/*.c ${root}/libs/${library}/src/*.cpp ${root}/libs/${library}/src/*.mm)
    foreach(file IN LISTS files)
      file(STRINGS ${root}/${file} lines REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]deckcast/[a-z0-9_]+/")
      foreach(line IN LISTS lines)
        string(REGEX MATCH "deckcast/([a-z0-9_]+)/" match "${line}")
        dc_kit_error(${library} ${CMAKE_MATCH_1} error)
        if(error)
          list(APPEND errors "${file}: ${error}")
        endif()
      endforeach()
    endforeach()
  endforeach()
  list(REMOVE_DUPLICATES errors)
  set(${out_errors} "${errors}" PARENT_SCOPE)
endfunction()
