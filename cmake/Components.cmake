# SPDX-License-Identifier: GPL-3.0-or-later
# Selects the core libraries to build. An application that uses only some libraries sets
# DC_LIBRARIES, for example to "tags;ui". Then CMake adds the libraries that they need, and
# Dependencies.cmake finds only the third-party libraries of the selected libraries.
#
# For each library <name>, this file sets DC_LIB_<name> to ON or OFF. dc_base and dc_formats
# are always ON, because they need no third-party library. DC_WITH_FFMPEG, DC_WITH_NET,
# DC_WITH_NDI and DC_BUILD_UI still turn off dc_media, dc_net, dc_ndi and dc_ui. dc_stems is built
# only with DC_WITH_STEMS=ON.

set(DC_LIBRARIES "all" CACHE STRING
  "The core libraries to build: \"all\", or a list such as \"tags;ui\". CMake adds the libraries that they need.")

# The libraries, and the libraries that each one needs.
set(_dc_all_libraries base formats dsp fx media audio db tags library assets exchange analysis cd fs mastering dvd minidisc net object backup ndi obs control stems ui)
set(_dc_needs_dsp base)
set(_dc_needs_fx base)
set(_dc_needs_media base formats)
set(_dc_needs_audio base dsp formats)
set(_dc_needs_db base)
set(_dc_needs_tags base)
set(_dc_needs_library base db formats tags)
set(_dc_needs_assets base db)
set(_dc_needs_exchange base db library)
set(_dc_needs_analysis base dsp formats)
set(_dc_needs_stems base dsp)  # Also dc_net, for the model download, when it is built.
set(_dc_needs_cd base)
set(_dc_needs_fs base cd formats)  # dc_cd gives the MD5 of the EWF images.
set(_dc_needs_mastering base dsp formats cd fx)
set(_dc_needs_dvd base)
set(_dc_needs_minidisc base)
set(_dc_needs_net base)
set(_dc_needs_object base net)
set(_dc_needs_backup base db assets)
set(_dc_needs_ndi base)
set(_dc_needs_obs base)
set(_dc_needs_control base)
set(_dc_needs_ui base)

if(DC_LIBRARIES STREQUAL "all" OR DC_LIBRARIES STREQUAL "")
  set(_dc_selected ${_dc_all_libraries})
else()
  set(_dc_selected ${DC_LIBRARIES} base formats)
  list(JOIN _dc_all_libraries ", " _dc_all_text)
  foreach(_dc_name IN LISTS DC_LIBRARIES)
    if(NOT _dc_name IN_LIST _dc_all_libraries)
      message(FATAL_ERROR "DC_LIBRARIES: \"${_dc_name}\" is not a core library. Use one of: ${_dc_all_text}")
    endif()
  endforeach()
  # Add the libraries that the selected libraries need, until nothing changes.
  set(_dc_changed TRUE)
  while(_dc_changed)
    set(_dc_changed FALSE)
    foreach(_dc_name IN LISTS _dc_selected)
      foreach(_dc_need IN LISTS _dc_needs_${_dc_name})
        if(NOT _dc_need IN_LIST _dc_selected)
          list(APPEND _dc_selected ${_dc_need})
          set(_dc_changed TRUE)
        endif()
      endforeach()
    endforeach()
  endwhile()
endif()

foreach(_dc_name IN LISTS _dc_all_libraries)
  if(_dc_name IN_LIST _dc_selected)
    set(DC_LIB_${_dc_name} ON)
  else()
    set(DC_LIB_${_dc_name} OFF)
  endif()
endforeach()
if(NOT DC_WITH_FFMPEG)
  set(DC_LIB_media OFF)
endif()
if(NOT DC_WITH_NET)
  set(DC_LIB_net OFF)
  set(DC_LIB_object OFF)
endif()
if(NOT DC_WITH_NDI)
  set(DC_LIB_ndi OFF)
endif()
if(NOT DC_BUILD_UI)
  set(DC_LIB_ui OFF)
endif()
if(NOT DC_WITH_STEMS)
  set(DC_LIB_stems OFF)
endif()

set(_dc_built "")
foreach(_dc_name IN LISTS _dc_all_libraries)
  if(DC_LIB_${_dc_name})
    list(APPEND _dc_built dc_${_dc_name})
  endif()
endforeach()
list(JOIN _dc_built " " _dc_built_text)
message(STATUS "DeckCast core libraries: ${_dc_built_text}")
