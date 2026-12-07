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

Do these steps:

1. Configure: `cmake --preset <preset>`
2. Build: `cmake --build --preset <preset>`
3. Test: `ctest --preset <preset>`

vcpkg reads `vcpkg.json` and builds the dependencies the first time. Later builds use its binary cache.

## Build without vcpkg

The `dev` preset downloads missing libraries with CMake `FetchContent`. Use it for a quick local build:

```
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

`FetchContent` cannot build FFmpeg. Without vcpkg, install the FFmpeg development packages, which CMake finds through `pkg-config`. On Debian and Ubuntu:

```
sudo apt-get install pkg-config libavcodec-dev libavformat-dev libswresample-dev libavutil-dev
```

To build without FFmpeg, set `DC_WITH_FFMPEG=OFF`. Then `dc_media` is not built.

The `linux-i686` preset also uses `FetchContent`. It needs the `g++-multilib` package and the 32-bit FFmpeg packages:

```
sudo dpkg --add-architecture i386
sudo apt-get update
sudo apt-get install g++-multilib libavcodec-dev:i386 libavformat-dev:i386 libswresample-dev:i386 libavutil-dev:i386
```

## Sanitizers

The `asan` preset adds AddressSanitizer and UndefinedBehaviorSanitizer. The `tsan` preset adds ThreadSanitizer. Both use clang on Linux.

## Test labels

CTest labels select groups of tests:

| Label | Tests | Runs in CI |
| --- | --- | --- |
| `unit` | Fast tests with no hardware | Yes |
| `golden` | Tests that compare output with reference files | Yes |
| `hardware` | Tests that need a CD drive or an audio device | No |
| `network` | Tests that need the internet | No |

To run one label: `ctest --preset <preset> -L hardware`.

## Options

| Option | Default | Effect |
| --- | --- | --- |
| `DC_BUILD_TESTS` | ON | Builds the test executables |
| `DC_BUILD_UI` | ON | Builds `dc_ui` (when it exists) |
| `DC_WITH_LINK` | OFF | Builds Ableton Link support. GPL-only: keep it OFF in the commercial build |
| `DC_WITH_STEMS` | OFF | Builds AI stem separation |
| `DC_WITH_ASIO` | OFF | Builds the ASIO audio backend |
| `DC_WITH_FFMPEG` | ON | Builds `dc_media`. It needs FFmpeg 6.0 or later |
| `DC_FETCH_DEPS` | OFF | Downloads missing libraries with `FetchContent` |
| `DC_WARNINGS_AS_ERRORS` | OFF | Treats warnings as errors. The presets set it ON |
