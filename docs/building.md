# Building and testing

## Requirements

- CMake 3.25 or later
- A C++20 compiler: MSVC 2022, clang 16 or later, or GCC 12 or later
- Ninja (Linux and macOS)
- vcpkg, with the environment variable `VCPKG_ROOT` set to its folder

## Build with vcpkg

Use the preset for your platform:

| Platform | Preset |
| --- | --- |
| Windows, 64-bit, MSVC | `windows-msvc` |
| Windows, 32-bit, MSVC | `windows-msvc-x86` |
| Windows, 64-bit, clang-cl | `windows-clang` |
| Linux, GCC | `linux-gcc` |
| Linux, clang | `linux-clang` |
| macOS, Apple clang | `macos-clang` |
| Linux, GCC, Release, benchmarks only | `linux-bench` |

Do these steps:

1. Configure: `cmake --preset <preset>`
2. Build: `cmake --build --preset <preset>`
3. Test: `ctest --preset <preset>`

vcpkg reads `vcpkg.json` and builds the dependencies the first time. Later builds use its binary cache.

`vcpkg.json` pins all versions with `builtin-baseline`: the vcpkg commit of release 2026.10.16, the same release that CI uses. Your vcpkg must be a Git clone that contains this commit. If vcpkg reports that it cannot find the baseline, run `git pull` in the vcpkg folder. Put vcpkg in a short path with no spaces, for example `C:\vcpkg` or `~/vcpkg`, and set `VCPKG_ROOT` to it. The Visual Studio developer prompt sets `VCPKG_ROOT` to the copy in Visual Studio; set it again to your clone in that window.

When CI moves to a new vcpkg release, change `VCPKG_TAG` in `.github/workflows/ci.yml` and `builtin-baseline` in `vcpkg.json` together.

## Build without vcpkg

The `dev` preset downloads missing libraries with CMake `FetchContent`. Use it for a quick local build:

```
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

`FetchContent` cannot build FFmpeg. Without vcpkg, install the FFmpeg development packages, which CMake finds through `pkg-config`. On Debian and Ubuntu:

```
sudo apt-get install pkg-config libavcodec-dev libavformat-dev libswresample-dev libswscale-dev libavutil-dev
```

To build without FFmpeg, set `DC_WITH_FFMPEG=OFF`. Then `dc_media`, `open_file_reader` and `dc_play` are not built.

`FetchContent` cannot build libcurl either, because libcurl needs a TLS library. Without vcpkg, install the libcurl development package. On Debian and Ubuntu:

```
sudo apt-get install libcurl4-openssl-dev
```

To build without libcurl, set `DC_WITH_NET=OFF`. Then `dc_net`, `dc_client`, `dc_server`, `dc_object`, `dc_obs` and `dc_venue_web` are not built.

The web server of `dc_server` needs Drogon. It is OFF by default. Set `DC_WITH_SERVER=ON` to build it, with a vcpkg preset or with the Drogon package of the system (`libdrogon-dev` on Debian and Ubuntu). The package of Debian and Ubuntu has no TLS, so use it only for development.

### NetMD download keys

The NetMD download of `dc_minidisc` needs keys. The keys are not in the source tree. To build them in, write a key file outside the source tree, with one key on each line in the form `name = hexadecimal bytes`, and set `DC_NETMD_KEY_FILE` to its path (a CMake option or an environment variable). The build writes the keys into a generated file in the build folder. CI writes the key file from the `NETMD_KEYS` secret. Without a key file, the build has no NetMD download, and the other MiniDisc functions work. Do not commit the key file or the generated file.

The key file has these entries. Lines that start with `#` are comments.

| Entry | Bytes | Contents |
| --- | --- | --- |
| `root_key` | 16 | The root key of the EKB |
| `ekb_id` | 4 | The EKB id |
| `ekb_depth` | 4 | The depth of the EKB |
| `ekb_chain` | 16 for each key | The key chain of the EKB |
| `ekb_signature` | 24 | The signature of the EKB |
| `kek` | 8 | The key-encryption key |
| `content_id` | 20 | The content id |

The entries `alt_root_key`, `alt_ekb_id`, `alt_ekb_depth`, `alt_ekb_chain` and `alt_ekb_signature` are optional. They give a second EKB for some decks with a damaged key store. Give all five or none.

Without vcpkg, CMake finds Chromaprint (for the fingerprints of `dc_analysis`) through `pkg-config` (`libchromaprint-dev` on Debian and Ubuntu). When it does not find it, `FetchContent` gets Chromaprint 1.6.0 and builds it as a static library with its own FFT (KissFFT). Never build Chromaprint with FFTW, which has the GPL licence. To build without fingerprints, set `DC_WITH_CHROMAPRINT=OFF`.

`FetchContent` gets miniaudio for `dc_audio` with `git`, at a pinned commit. miniaudio loads the Linux audio libraries (ALSA, PulseAudio, JACK) when the program runs, so the build needs no audio development packages.

`FetchContent` gets TagLib for `dc_tags` with `git`, at version 2.3.1, and builds it. TagLib uses zlib when CMake finds it (`zlib1g-dev` on Debian and Ubuntu).

`FetchContent` gets the SQLite 3.53.4 amalgamation for `dc_db` from sqlite.org and builds it as a static library.

`FetchContent` gets libebur128 for `dc_dsp` with `git`, at version 1.2.6, and builds its one C file as a static library.

`FetchContent` gets xxHash for `dc_base` with `git`, at version 0.8.3. `dc_base` uses its header only, for XXH3.

`FetchContent` gets BLAKE3 for `dc_assets` with `git`, at version 1.8.2, and builds its C library with the SIMD code for the processor.

PFFFT for `dc_dsp` comes from the maintained fork on GitHub (`marton78/pffft`), version 1.3.2, because the Bitbucket repository of the original is deactivated. The vcpkg presets build it with the overlay port in `ports/pffft`. Without vcpkg, `FetchContent` gets the same commit with `git`. Both builds make the single precision library only.

## Database server back ends

The server back ends of `dc_db` are optional. Each has a build option, which is OFF by default:

| Option | Server | Client library |
| --- | --- | --- |
| `DC_WITH_MYSQL` | MySQL and MariaDB | MariaDB Connector/C |
| `DC_WITH_POSTGRESQL` | PostgreSQL | libpq |
| `DC_WITH_SQLSERVER` | SQL Server | ODBC: built into Windows, unixODBC on Linux and macOS |
| `DC_WITH_FIREBIRD` | Firebird, server or embedded | fbclient, loaded when the program runs. The build needs nothing |

With vcpkg, add the manifest features `mysql`, `postgresql` and `sqlserver` (`-DVCPKG_MANIFEST_FEATURES=mysql;postgresql;sqlserver`). Without vcpkg, install the client packages. On Debian and Ubuntu:

```
sudo apt-get install libmariadb-dev libpq-dev unixodbc-dev tdsodbc
```

To run the Firebird tests, install fbclient (`libfbclient2`). For the embedded engine, also install `firebird3.0-server-core`.

The `linux-servers` preset sets all four options. Its server tests need test servers. See [modules/db.md](modules/db.md#test-servers).

The `linux-i686` preset also uses `FetchContent`. It needs the `g++-multilib` package and the 32-bit FFmpeg packages:

```
sudo dpkg --add-architecture i386
sudo apt-get update
sudo apt-get install g++-multilib zlib1g-dev:i386 libavcodec-dev:i386 libavformat-dev:i386 libswresample-dev:i386 libswscale-dev:i386 libavutil-dev:i386
```

## Faster builds with ccache

ccache keeps compiled object files. A later build that compiles the same source with the same flags uses the kept file. To use it, set these environment variables before you configure:

```
CMAKE_C_COMPILER_LAUNCHER=ccache
CMAKE_CXX_COMPILER_LAUNCHER=ccache
```

ccache needs a Ninja or Makefile generator. On Windows, the Visual Studio generator cannot use it. Use a `-ninja` preset (`windows-msvc-ninja`, `windows-msvc-x86-ninja` or `windows-clang-ninja`) from a developer command prompt for the same architecture. These presets put the debug data in the object files (`/Z7`), because ccache cannot cache a shared PDB file.

## Caches in CI

CI keeps these caches between runs. Each job restores them at the start and saves them at the end, also when the job fails. The build and benchmark jobs use the shared actions `setup-build` and `save-build-caches` of [deckcast/.github](https://github.com/deckcast/.github), which the programs use too. Its `docs/ci-caches.md` gives the full rules.

| Cache | Contents | Shared by |
| --- | --- | --- |
| vcpkg tool | The cloned and bootstrapped vcpkg | Jobs on the same OS |
| vcpkg packages | Built packages and source downloads, for example FFmpeg | Jobs with the same triplet |
| ccache | Object files of core and its tests | One job |
| i686 | ccache and the `FetchContent` sources | The `linux-i686` job |

A job saves the vcpkg packages only when it built or downloaded something. Thus a long first build of FFmpeg is kept even when a test fails or the run is cancelled. A new push to a pull request cancels the older run of that pull request.

A change that touches only documentation (`docs/`, Markdown files and `LICENSE`) does not start CI. Documentation changes only update the website.

## Sanitizers

The `asan` preset adds AddressSanitizer and UndefinedBehaviorSanitizer. The `tsan` preset adds ThreadSanitizer. Both use clang on Linux.

## ONNX Runtime

`dc_stems` (`DC_WITH_STEMS=ON`) needs ONNX Runtime. CMake gets it in this order:

1. `DC_ONNXRUNTIME_ROOT`: the folder of an ONNX Runtime package, with `include/` and `lib/`.
2. `find_package(onnxruntime)`: an ONNX Runtime that CMake can find, for example from the system.
3. The release package of Microsoft (version 1.32.0, with a SHA-256 check). CMake downloads it with `FetchContent`, also without `DC_FETCH_DEPS`, because the vcpkg port builds ONNX Runtime from source, which takes hours.

There are release packages for Windows x64 and ARM64, macOS ARM64 and Linux x64 and ARM64. For 32-bit Windows and Intel macOS, set `DC_ONNXRUNTIME_ROOT` to your own ONNX Runtime build.

The build copies `onnxruntime.dll` next to the Windows test and example programs. A product must also ship the ONNX Runtime library next to the program.

## Test labels

CTest labels select groups of tests:

| Label | Tests | Runs in CI |
| --- | --- | --- |
| `unit` | Fast tests with no hardware | Yes |
| `golden` | Tests that compare output with reference files | Yes |
| `hardware` | Tests that need a CD drive or an audio device | No |
| `network` | Tests that need the internet | No |

To run one label: `ctest --preset <preset> -L hardware`.

The test presets stop a test after 10 minutes. Without this limit, ctest waits forever for a test that hangs.

## Build only some libraries

An application that uses only some core libraries sets `DC_LIBRARIES` to a list of library names without the `dc_` prefix. For example, `-DDC_LIBRARIES="tags;ui"` builds `dc_tags` and `dc_ui`. CMake adds the libraries that the selected libraries need: `dc_library` adds `dc_db` and `dc_tags`, and `dc_mastering` adds `dc_dsp` and `dc_cd`. `dc_base` and `dc_formats` are always built, because they need no third-party library. `kit:<kit>` selects all the libraries of a kit that have no window code, for example `-DDC_LIBRARIES="kit:library;ui"`. See [kits.md](kits.md). CMake finds only the third-party libraries of the libraries that it builds:

| Library | Third-party libraries |
| --- | --- |
| `dc_base` (also each other library) | xxHash (header only) |
| `dc_dsp` (also `dc_audio`, `dc_analysis` and `dc_mastering`) | libebur128, PFFFT |
| `dc_audio` | miniaudio |
| `dc_media` | FFmpeg |
| `dc_db` (also `dc_library`, `dc_exchange`, `dc_broadcast` and `dc_venue`) | SQLite, zlib, nlohmann/json, and the clients of the server back ends that are ON |
| `dc_tags` (also `dc_library` and `dc_exchange`) | TagLib |
| `dc_exchange` | pugixml |
| `dc_assets` | BLAKE3, and libcurl through `dc_object` when `DC_WITH_NET` is ON |
| `dc_net` (also `dc_object`) | libcurl, and OpenSSL for encrypted WebSocket connections when it is available |
| `dc_client` | OpenSSL (crypto only), nlohmann/json, and libcurl through `dc_net` |
| `dc_server` (also `dc_venue_web`) | OpenSSL (crypto only), the libraries of `dc_db` and `dc_net`, and Drogon with `DC_WITH_SERVER=ON` |
| `dc_object` | nlohmann/json |
| `dc_obs` | nlohmann/json, and libcurl through `dc_net` |
| `dc_backup` | OpenSSL (crypto only), nlohmann/json |
| `dc_control` | nlohmann/json, pugixml, `dc_net` for Art-Net (only when it is built), and Core MIDI and IOKit on macOS, and winmm, hid and setupapi on Windows (parts of the system) |
| `dc_ui` | FreeType, HarfBuzz, stb, ThorVG |
| `dc_ndi` | None. It loads the NDI runtime when the program runs |
| `dc_stems` (only with `DC_WITH_STEMS=ON`) | ONNX Runtime |
| `dc_base`, `dc_formats`, `dc_cd`, `dc_fx` | None |

`DC_WITH_FFMPEG=OFF`, `DC_WITH_NET=OFF`, `DC_WITH_NDI=OFF` and `DC_BUILD_UI=OFF` still turn off `dc_media`, `dc_net` (with `dc_client`, `dc_server`, `dc_object`, `dc_obs` and `dc_venue_web`), `dc_ndi` and `dc_ui`. `dc_stems` is built only when `DC_WITH_STEMS` is ON. The configure step writes the list of libraries that it builds.

## AcoustID application key

The online song lookup of `dc_net` needs the application key of DeckCast at AcoustID. Set the environment variable `DECKCAST_ACOUSTID_API_KEY` before CMake configures the build. The key goes to a generated source file in the build folder, not to the CMake cache. Without it, the build has no key and the online lookup is off. Release jobs take it from the organisation secret of the same name. See [specs/removable-drives.md](specs/removable-drives.md) section 4.3.

## Options

| Option | Default | Effect |
| --- | --- | --- |
| `DC_LIBRARIES` | `all` | The core libraries to build, for example `tags;ui` or `kit:library;ui`. CMake adds the libraries that they need. See [Build only some libraries](#build-only-some-libraries) |
| `DC_BUILD_TESTS` | ON | Builds the test executables |
| `DC_BUILD_UI` | ON | Builds `dc_ui` (when it exists) |
| `DC_WITH_LINK` | OFF | Builds Ableton Link support. GPL-only: keep it OFF in the commercial build |
| `DC_WITH_STEMS` | OFF | Builds `dc_stems`: AI stem separation with ONNX Runtime. See [ONNX Runtime](#onnx-runtime) |
| `DC_WITH_ASIO` | OFF | Builds the ASIO audio backend |
| `DC_WITH_FFMPEG` | ON | Builds `dc_media`. It needs FFmpeg 6.0 or later |
| `DC_WITH_CHROMAPRINT` | ON | Builds the acoustic fingerprints of `dc_analysis` with Chromaprint (LGPL-2.1) |
| `DC_WITH_SERVER` | OFF | Builds the web server of `dc_server` with Drogon. Without it, the other parts of `dc_server` are built. See [modules/server.md](modules/server.md) |
| `DC_WITH_MYSQL` | OFF | Builds the MySQL and MariaDB back end of `dc_db` |
| `DC_WITH_POSTGRESQL` | OFF | Builds the PostgreSQL back end of `dc_db` |
| `DC_WITH_SQLSERVER` | OFF | Builds the SQL Server back end of `dc_db` |
| `DC_WITH_FIREBIRD` | OFF | Builds the Firebird back end of `dc_db` |
| `DC_WITH_NDI` | OFF (the presets set ON) | Builds `dc_ndi`. See [modules/ndi.md](modules/ndi.md) |
| `DC_BUILD_BENCHMARKS` | OFF (the presets set ON) | Builds the Google Benchmark executables. See [benchmarks.md](benchmarks.md) |
| `DC_BUILD_EXAMPLES` | ON | Builds the example programs, for example `dc_play` |
| `DC_FETCH_DEPS` | OFF | Downloads missing libraries with `FetchContent` |
| `DC_WARNINGS_AS_ERRORS` | OFF | Treats warnings as errors. The presets set it ON |

## Presets of the programs

The programs (Air, Dub, Keep and Label) use the presets in `cmake/presets/app-presets.json`. The `CMakePresets.json` file of a program includes this file from `external/core` and has only the presets that are special to the program, for example the package presets of Dub.

The shared presets do not know the name of the program. Thus they set `DC_APP_BUILD_TESTS`, `DC_APP_BUILD_BENCHMARKS` and `DC_APP_BUILD_APP`. A program declares its options with `dc_app_option()` from `cmake/AppOptions.cmake`, which uses these variables as the defaults. For example, `dc_app_option(DUB_BUILD_TESTS TESTS "..." ON)` gives `DUB_BUILD_TESTS` the value of `DC_APP_BUILD_TESTS`. A value on the command line wins.

The `linux-bench` preset builds Release without the tests and without the window program, because the benchmarks do not use them.
