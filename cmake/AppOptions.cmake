# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors
#
# dc_app_option(<variable> <kind> "<help>" <default>)
#
# Declares an option of a DeckCast program, for example DUB_BUILD_TESTS. The shared presets of core
# (cmake/presets/app-presets.json) do not know the name of the program, so they set DC_APP_BUILD_<kind>
# (TESTS, BENCHMARKS or APP). When that variable is set, it is the default of the option. An option
# that is already in the cache, or that is set on the command line, keeps its value.
function(dc_app_option variable kind help default)
  if(DEFINED DC_APP_BUILD_${kind})
    set(default ${DC_APP_BUILD_${kind}})
  endif()
  option(${variable} "${help}" ${default})
endfunction()
