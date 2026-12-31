# Kits

A kit is a group of core libraries for one subject. A kit sets which libraries can use which. It is not one large library: a program still builds only the libraries that it needs.

[cmake/Kits.cmake](../cmake/Kits.cmake) is the source of the kits and the rules. When you change the rules, change that file and this document.

## The kits

| Kit | Libraries | Planned libraries | Can use |
| --- | --- | --- | --- |
| `base` | `dc_base`, `dc_formats`, `dc_net`, `dc_db`, `dc_testing` | | No other kit |
| `media` | `dc_media`, `dc_tags`, `dc_ndi` | `dc_stream` | `base` |
| `audio` | `dc_dsp`, `dc_fx`, `dc_audio`, `dc_analysis`, `dc_stems` | | `base`, `media` |
| `control` | `dc_control`, `dc_obs` | `dc_control_ui` | `base` |
| `library` | `dc_library`, `dc_exchange` | `dc_library_ui` | `base`, `media` |
| `connection` | `dc_server`, `dc_client` | | `base` |
| `storage` | `dc_assets`, `dc_object`, `dc_backup` | | `base`, `connection` |
| `disc` | `dc_fs`, `dc_cd`, `dc_dvd`, `dc_vcd`, `dc_sacd`, `dc_minidisc`, `dc_analog`, `dc_mastering`, `dc_fs_jobs`, `dc_disc_jobs` | `dc_disc_ui` | `base`, `media`, `audio` |
| `broadcast` | `dc_broadcast`, `dc_broadcast_ui` | | `base`, `media`, `audio`, `control`, `library`, `storage`, `connection` |
| `venue` | `dc_venue`, `dc_venue_screens`, `dc_venue_web`, `dc_venue_ui` | | `base`, `media`, `audio`, `control`, `library`, `storage`, `connection` |
| `gui` | `dc_ui`, `dc_app` | | Only `dc_base` |
| `visuals` | | `dc_visual` | `base`, `media`, `audio`, `control`, `gui` |

## Rules

1. A library can use the libraries of its own kit and of the kits in the column "Can use".
2. A library with a name that ends in `_ui` is a screen library. It can also use the `gui` and `visuals` kits. Only a screen library of the same kit can use it.
3. The `broadcast` and `venue` kits do not use each other. When both need a feature, put it in a kit that both can use.
4. Put a feature in a kit only when two programs use it.
5. Core does not use code from a program repository. When two kits must work together and the rules do not permit it, the program connects them. For example, Dub puts a finished rip into the music library.

## Checks

| Check | When | What it reads |
| --- | --- | --- |
| `dc_check_kit_links()` | Each configure step | The links between the CMake targets, also the optional links |
| `cmake -P cmake/CheckKits.cmake` | CI, job "Format and doc summaries" | The `#include` lines of the headers and sources |
| `cmake -P cmake/tests/kits_test.cmake` | The same CI job | The rules and the two checks above, with examples that must fail |

The checks do not read tests and benchmarks. For example, the tests of `dc_assets` use `dc_library`.

## Add a library

1. Add the name without `dc_` to its kit in `cmake/Kits.cmake`. A planned library is there already.
2. Put a screen library in `_dc_kit_<kit>_screens`.
3. Add the library and the libraries that it needs to `cmake/Components.cmake`.
4. Add the library to the list in the top `CMakeLists.txt`, after the libraries that it uses.
5. Update the tables in this document and in [architecture.md](architecture.md).
