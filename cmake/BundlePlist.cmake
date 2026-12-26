# SPDX-License-Identifier: GPL-3.0-or-later
# The Info.plist of a macOS app bundle. The functions do nothing on the other systems.
#
#   dc_use_microphone(<target> "<reason>")
#     Lets a program record audio. macOS shows the reason when it asks the person for the permission. It stops a program
#     that records without a reason in its Info.plist. The reason must not have the characters < > &.

include_guard(GLOBAL)

# Adds entries to the Info.plist of an app bundle: the standard file of CMake, or the file that an earlier call made,
# with the entries before its end.
function(dc_add_plist_entries target entries)
  if(NOT APPLE)
    return()
  endif()
  set(plist "${CMAKE_CURRENT_BINARY_DIR}/${target}_Info.plist.in")
  get_target_property(present ${target} MACOSX_BUNDLE_INFO_PLIST)
  if(NOT present)
    set(present "${CMAKE_ROOT}/Modules/MacOSXBundleInfo.plist.in")
  endif()
  file(READ "${present}" content)
  string(FIND "${content}" "</dict>" end REVERSE)
  string(SUBSTRING "${content}" 0 ${end} head)
  string(SUBSTRING "${content}" ${end} -1 tail)
  file(WRITE "${plist}" "${head}${entries}${tail}")
  set_target_properties(${target} PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${plist}")
endfunction()

# Lets a program record audio. See the top of this file.
function(dc_use_microphone target reason)
  dc_add_plist_entries(${target} "\t<key>NSMicrophoneUsageDescription</key>\n\t<string>${reason}</string>\n")
endfunction()
