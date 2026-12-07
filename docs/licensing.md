# Licensing

## Core

Core is free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later). The full text is in [LICENSE](../LICENSE).

A commercial licence is also available. It permits use of core in a closed-source product. For terms, contact [Neo-Desktop](https://github.com/Neo-Desktop) on GitHub.

## Dependencies

The default build uses only libraries with permissive or LGPL licences. The commercial build can then use the same set.

1. Put each GPL-only library behind a CMake option that is OFF by default.
2. Keep these options OFF in the commercial build.
3. Link LGPL libraries, such as FFmpeg, as shared libraries.

Current GPL-only option: `DC_WITH_LINK` (Ableton Link).
