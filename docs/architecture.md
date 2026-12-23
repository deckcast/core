# Architecture

Core has 17 libraries in three layers, and the `dc_ui` toolkit in a fourth layer. A library can use only libraries in its own layer or a lower layer. Each library is a CMake target with the name `deckcast::<name>`.

## Layers

| Layer | Libraries |
| --- | --- |
| 1 Base | `dc_base` |
| 2 Signal | `dc_audio`, `dc_dsp`, `dc_media`, `dc_formats` |
| 3 Feature | `dc_fx`, `dc_analysis`, `dc_stems`, `dc_tags`, `dc_db`, `dc_library`, `dc_assets`, `dc_backup`, `dc_exchange`, `dc_venue`, `dc_cd`, `dc_fs`, `dc_mastering`, `dc_dvd`, `dc_sacd`, `dc_minidisc`, `dc_net`, `dc_object`, `dc_ndi`, `dc_obs`, `dc_control` |
| 4 UI | `dc_ui` |

These libraries exist now: `dc_base`, `dc_audio`, `dc_dsp`, `dc_fx`, `dc_media`, `dc_formats`, `dc_analysis`, `dc_tags`, `dc_db`, `dc_library`, `dc_assets`, `dc_backup`, `dc_exchange`, `dc_venue`, `dc_net`, `dc_object`, `dc_ndi`, `dc_obs`, `dc_cd`, `dc_fs`, `dc_mastering`, `dc_dvd`, `dc_sacd`, `dc_minidisc`, `dc_control`, `dc_stems` and `dc_ui`. The other libraries come in the later phases of the roadmap.

## Rules

1. Public headers do not include platform headers or UI headers.
2. Platform code is in `src/platform/<os>/` inside the library that needs it.
3. Libraries in layers 1 to 3 never use `dc_ui`.
4. `dc_ui` uses only `dc_base` from core.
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
