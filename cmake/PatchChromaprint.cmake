# SPDX-License-Identifier: GPL-3.0-or-later
# Renames the "docs" target of Chromaprint 1.6.0 to "chromaprint_docs". TagLib also adds a target
# "docs", and CMake refuses two targets with one name. The FetchContent build of Chromaprint runs this
# script in its source folder as the patch step. It is safe to run again.
file(READ CMakeLists.txt _dc_text)
string(REPLACE "add_custom_target(docs doxygen)" "add_custom_target(chromaprint_docs doxygen)" _dc_text "${_dc_text}")
file(WRITE CMakeLists.txt "${_dc_text}")
