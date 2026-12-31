# Architecture

Core has 35 libraries in five layers, and `dc_testing` for the tests. A library can use only libraries in its own layer or a lower layer. The libraries are also in 12 kits, and each kit can use only some of the other kits. [kits.md](kits.md) gives the kits and their rules. Each library is a CMake target with the name `deckcast::<name>`.

## Layers

| Layer | Libraries |
| --- | --- |
| 1 Base | `dc_base` |
| 2 Signal | `dc_audio`, `dc_dsp`, `dc_media`, `dc_formats` |
| 3 Feature | `dc_fx`, `dc_analysis`, `dc_stems`, `dc_tags`, `dc_db`, `dc_library`, `dc_assets`, `dc_backup`, `dc_exchange`, `dc_broadcast`, `dc_venue`, `dc_venue_screens`, `dc_venue_web`, `dc_cd`, `dc_fs`, `dc_fs_jobs`, `dc_disc_jobs`, `dc_mastering`, `dc_dvd`, `dc_vcd`, `dc_sacd`, `dc_minidisc`, `dc_analog`, `dc_net`, `dc_client`, `dc_server`, `dc_object`, `dc_ndi`, `dc_obs`, `dc_control` |
| 4 UI | `dc_ui`, `dc_app`. Planned: `dc_visual` |
| 5 Screens | `dc_broadcast_ui`, `dc_venue_ui`. Planned: the other screen libraries of the kits, for example `dc_library_ui` |

## Rules

1. Public headers do not include platform headers or UI headers.
2. Platform code is in `src/platform/<os>/` inside the library that needs it.
3. Libraries in layers 1 to 3 never use a library in layers 4 and 5. Thus the servers build no window code.
4. `dc_ui` uses only `dc_base` from core. `dc_app` uses only `dc_ui` and `dc_base`.
5. The audio callback must not allocate memory, lock a mutex or do file or network I/O. This applies to `dc_audio`, `dc_dsp` and `dc_fx`. Use `dc::testing::AllocGuard` in a test to prove it (see [modules/testing.md](modules/testing.md)).
6. Functions return `dc::Result<T>` for failures that can occur in normal use. They do not throw exceptions for these failures.

## Directory layout

```
libs/<name>/
  include/deckcast/<name>/   public headers
  src/                       implementation
  src/platform/<os>/         platform code
  tests/                     GoogleTest files, named *_test.cpp
  CMakeLists.txt             one dc_add_library() call
```
