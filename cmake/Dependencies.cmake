# SPDX-License-Identifier: GPL-3.0-or-later
# Finds third-party libraries. vcpkg supplies them in normal builds.
# With DC_FETCH_DEPS=ON, FetchContent downloads a missing library instead.

include(FetchContent)

# Declares a dependency that is a commit of a GitHub project. It downloads the archive of the commit and not a git clone:
# a clone has the full history, which is 400 MB for ThorVG, and the CI keeps the sources of each preset in its cache.
# An archive has no submodules, so a project that needs them uses GIT_REPOSITORY.
# Usage: dc_declare_github(NAME OWNER/PROJECT COMMIT SHA256 [more arguments of FetchContent_Declare])
function(dc_declare_github name project commit hash)
  FetchContent_Declare(${name}
    URL "https://github.com/${project}/archive/${commit}.tar.gz"
    URL_HASH SHA256=${hash}
    ${ARGN})
endfunction()

find_package(Threads REQUIRED)

find_package(nlohmann_json 3.11 CONFIG QUIET)
if(NOT nlohmann_json_FOUND)
  if(NOT DC_FETCH_DEPS)
    message(FATAL_ERROR "nlohmann_json not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
  endif()
  FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
  FetchContent_MakeAvailable(nlohmann_json)
endif()

if(DC_BUILD_TESTS)
  find_package(GTest 1.14 CONFIG QUIET)
  if(NOT GTest_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "GoogleTest not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/releases/download/v1.15.2/googletest-1.15.2.tar.gz
      URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926)
    FetchContent_MakeAvailable(googletest)
    if(NOT TARGET GTest::gtest_main)
      add_library(GTest::gtest_main ALIAS gtest_main)
    endif()
  endif()
endif()

# Google Benchmark (Apache-2.0), only for the benchmark executables.
if(DC_BUILD_BENCHMARKS)
  find_package(benchmark 1.8 CONFIG QUIET)
  if(NOT benchmark_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "Google Benchmark not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
    dc_declare_github(benchmark google/benchmark 192ef10025eb2c4cdd392bc502f0c852196baa48 # v1.9.5
      f82705a2726d8f6cdcda274b841f6314dbfc6f731cdda06c946f310ec1cc3ad9)
    FetchContent_MakeAvailable(benchmark)
  endif()
endif()

# FFmpeg (LGPL). vcpkg supplies it through its FFMPEG wrapper. Other builds use pkg-config,
# for example with the libavcodec-dev packages on Debian and Ubuntu. FetchContent cannot build it.
if(DC_LIB_media)
  add_library(dc_ffmpeg INTERFACE)
  add_library(deckcast::ffmpeg ALIAS dc_ffmpeg)
  find_package(FFMPEG QUIET)
  if(FFMPEG_FOUND AND FFMPEG_LIBRARIES)
    target_include_directories(dc_ffmpeg SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(dc_ffmpeg INTERFACE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(dc_ffmpeg INTERFACE ${FFMPEG_LIBRARIES})
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(DC_FFMPEG QUIET IMPORTED_TARGET libavformat libavcodec libswresample libswscale libavutil)
    endif()
    if(NOT DC_FFMPEG_FOUND)
      message(FATAL_ERROR "FFmpeg not found. Use a vcpkg preset, install the FFmpeg development packages "
                          "(libavformat, libavcodec, libswresample, libswscale, libavutil), or set DC_WITH_FFMPEG=OFF.")
    endif()
    target_link_libraries(dc_ffmpeg INTERFACE PkgConfig::DC_FFMPEG)
  endif()
endif()

# Chromaprint (MIT code, LGPL-2.1 as a whole): the audio fingerprints of dc_analysis. vcpkg installs it
# with the FFT of FFmpeg (LGPL). Other builds use pkg-config (libchromaprint-dev on Debian and Ubuntu).
# Without both, FetchContent downloads version 1.6.0 and builds it as a static library with its own
# KISS FFT (BSD). Do not build it with FFTW: FFTW is GPL, and the commercial build cannot use it.
if(DC_LIB_analysis AND DC_WITH_CHROMAPRINT)
  add_library(dc_chromaprint INTERFACE)
  add_library(deckcast::chromaprint ALIAS dc_chromaprint)
  find_package(Chromaprint CONFIG QUIET)
  if(Chromaprint_FOUND)
    target_link_libraries(dc_chromaprint INTERFACE Chromaprint::chromaprint)
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(DC_CHROMAPRINT QUIET IMPORTED_TARGET libchromaprint)
    endif()
    if(DC_CHROMAPRINT_FOUND)
      target_link_libraries(dc_chromaprint INTERFACE PkgConfig::DC_CHROMAPRINT)
    else()
      if(NOT DC_FETCH_DEPS)
        message(FATAL_ERROR "Chromaprint not found. Use a vcpkg preset, install libchromaprint-dev, "
                            "set DC_FETCH_DEPS=ON, or set DC_WITH_CHROMAPRINT=OFF.")
      endif()
      set(FFT_LIB kissfft CACHE STRING "" FORCE)
      set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
      set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
      set(_dc_shared "${BUILD_SHARED_LIBS}")
      set(BUILD_SHARED_LIBS OFF)
      # FindKissFFT of Chromaprint looks in CMAKE_SOURCE_DIR, which is core here. KISSFFT_ROOT
      # points it at the KissFFT copy in the Chromaprint sources.
      set(_dc_chromaprint_src "${FETCHCONTENT_BASE_DIR}/chromaprint-src")
      set(KISSFFT_ROOT "${_dc_chromaprint_src}/src/3rdparty/kissfft")
      FetchContent_Declare(chromaprint
        URL https://github.com/acoustid/chromaprint/releases/download/v1.6.0/chromaprint-1.6.0.tar.gz
        URL_HASH SHA256=9d33482e56a1389a37a0d6742c376139fa43e3b8a63d29003222b93db2cb40da
        SOURCE_DIR "${_dc_chromaprint_src}"
        PATCH_COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_LIST_DIR}/PatchChromaprint.cmake"
        EXCLUDE_FROM_ALL)
      FetchContent_MakeAvailable(chromaprint)
      set(BUILD_SHARED_LIBS "${_dc_shared}")
      FetchContent_GetProperties(chromaprint SOURCE_DIR _dc_chromaprint_dir)
      target_include_directories(dc_chromaprint SYSTEM INTERFACE "${_dc_chromaprint_dir}/src")
      target_compile_definitions(dc_chromaprint INTERFACE CHROMAPRINT_NODLL)
      target_link_libraries(dc_chromaprint INTERFACE chromaprint)
      dc_about_add_component(NAME chromaprint VERSION 1.6.0 LICENSE LGPL-2.1-or-later
                             HOMEPAGE https://github.com/acoustid/chromaprint
                             LICENSE_FILE "${_dc_chromaprint_dir}/LICENSE.md")
    endif()
  endif()
endif()

# miniaudio (MIT-0 or public domain): the playback devices of dc_audio. It is one header.
# vcpkg installs it. Without vcpkg, FetchContent downloads the pinned commit of version 0.11.25.
if(DC_LIB_audio)
  find_path(DC_MINIAUDIO_INCLUDE_DIR miniaudio.h)
  if(NOT DC_MINIAUDIO_INCLUDE_DIR)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "miniaudio not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    dc_declare_github(miniaudio mackron/miniaudio 9634bedb5b5a2ca38c1ee7108a9358a4e233f14d # 0.11.25
      1a3a79b80fc6f0b0cc155e28b954a598e0ddfa2db64e2afa8466be88c476fa55
      SOURCE_SUBDIR do-not-add-subdirectory)
    FetchContent_MakeAvailable(miniaudio)
    set(DC_MINIAUDIO_INCLUDE_DIR "${miniaudio_SOURCE_DIR}" CACHE PATH "The folder of miniaudio.h" FORCE)
  endif()
  add_library(dc_miniaudio INTERFACE)
  add_library(deckcast::miniaudio ALIAS dc_miniaudio)
  target_include_directories(dc_miniaudio SYSTEM INTERFACE "${DC_MINIAUDIO_INCLUDE_DIR}")
  target_link_libraries(dc_miniaudio INTERFACE Threads::Threads ${CMAKE_DL_LIBS})
  if(UNIX AND NOT APPLE)
    target_link_libraries(dc_miniaudio INTERFACE m)
  endif()
  if(APPLE)
    target_link_libraries(dc_miniaudio INTERFACE "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
  endif()
endif()

# TagLib (LGPL-2.1 or MPL-1.1): the metadata tags of dc_tags. vcpkg installs it.
# Without vcpkg, FetchContent downloads version 2.3.1 with its utfcpp submodule and builds it as a static library.
if(DC_LIB_tags)
  find_package(TagLib 2 CONFIG QUIET)
  add_library(dc_taglib INTERFACE)
  add_library(deckcast::taglib ALIAS dc_taglib)
  if(TagLib_FOUND)
    target_link_libraries(dc_taglib INTERFACE TagLib::tag)
  else()
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "TagLib not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(BUILD_BINDINGS OFF CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(taglib
      GIT_REPOSITORY https://github.com/taglib/taglib.git
      GIT_TAG 54ae7d8ac45755e286a5c574280f48d5bef93aef # v2.3.1
      GIT_SUBMODULES 3rdparty/utfcpp
      EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(taglib)
    # Built in the tree, TagLib does not give its header folders to the targets that use it.
    file(GLOB_RECURSE dc_taglib_headers LIST_DIRECTORIES false "${taglib_SOURCE_DIR}/taglib/*.h")
    set(dc_taglib_include_dirs "${taglib_BINARY_DIR}" "${taglib_BINARY_DIR}/taglib")
    foreach(header IN LISTS dc_taglib_headers)
      get_filename_component(dir "${header}" DIRECTORY)
      list(APPEND dc_taglib_include_dirs "${dir}")
    endforeach()
    list(REMOVE_DUPLICATES dc_taglib_include_dirs)
    target_include_directories(dc_taglib SYSTEM INTERFACE ${dc_taglib_include_dirs})
    target_link_libraries(dc_taglib INTERFACE tag)
  endif()
endif()

# pugixml (MIT): the XML parser of dc_exchange (rekordbox XML) and dc_control (Serato MIDI
# presets). vcpkg installs it.
# Without vcpkg, FetchContent downloads version 1.14 and builds it as a static library.
if(DC_LIB_exchange OR DC_LIB_control)
  find_package(pugixml 1.11 CONFIG QUIET)
  add_library(dc_pugixml INTERFACE)
  add_library(deckcast::pugixml ALIAS dc_pugixml)
  if(pugixml_FOUND)
    target_link_libraries(dc_pugixml INTERFACE pugixml::pugixml)
  else()
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "pugixml not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(PUGIXML_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(pugixml
      URL https://github.com/zeux/pugixml/releases/download/v1.14/pugixml-1.14.tar.gz
      URL_HASH SHA256=2f10e276870c64b1db6809050a75e11a897a8d7456c4be5c6b2e35a11168a015
      EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(pugixml)
    target_link_libraries(dc_pugixml INTERFACE pugixml::pugixml)
  endif()
endif()

# libebur128 (MIT): loudness (EBU R128 and ITU-R BS.1770), loudness range and true peak, for dc_dsp.
# vcpkg installs it. Without vcpkg, FetchContent downloads version 1.2.6 and builds its one C file
# as a static library.
if(DC_LIB_dsp)
  find_path(DC_EBUR128_INCLUDE_DIR ebur128.h)
  find_library(DC_EBUR128_LIBRARY NAMES ebur128)
  add_library(dc_ebur128 INTERFACE)
  add_library(deckcast::ebur128 ALIAS dc_ebur128)
  if(DC_EBUR128_INCLUDE_DIR AND DC_EBUR128_LIBRARY)
    target_include_directories(dc_ebur128 SYSTEM INTERFACE "${DC_EBUR128_INCLUDE_DIR}")
    target_link_libraries(dc_ebur128 INTERFACE "${DC_EBUR128_LIBRARY}")
  else()
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "libebur128 not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    enable_language(C)
    dc_declare_github(libebur128 jiixyj/libebur128 67b33abe1558160ed76ada1322329b0e9e058b02 # v1.2.6
      1b5c0793ba89c495cb9dae885a74361ddb878de77acead17ec7f4cf199c2f131
      SOURCE_SUBDIR do-not-add-subdirectory)
    FetchContent_MakeAvailable(libebur128)
    add_library(dc_ebur128_impl STATIC "${libebur128_SOURCE_DIR}/ebur128/ebur128.c")
    target_include_directories(dc_ebur128_impl SYSTEM PUBLIC "${libebur128_SOURCE_DIR}/ebur128")
    # The library uses <sys/queue.h>, which Windows does not have. The copy in the source tree is the same on all platforms.
    target_include_directories(dc_ebur128_impl PRIVATE "${libebur128_SOURCE_DIR}/ebur128/queue")
    set_target_properties(dc_ebur128_impl PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Third-party code: do not show its warnings, for example the SSE2 notice on 32-bit x86.
    target_compile_options(dc_ebur128_impl PRIVATE $<$<C_COMPILER_ID:MSVC>:/w> $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
    target_link_libraries(dc_ebur128 INTERFACE dc_ebur128_impl)
  endif()
  if(UNIX)
    target_link_libraries(dc_ebur128 INTERFACE m)
  endif()
endif()

# PFFFT (BSD-like FFTPACK licence): the FFT of dc_dsp, with SSE and NEON code. The source is the maintained
# fork on GitHub (marton78/pffft), version 1.3.2, because the Bitbucket repository of the original is
# deactivated. vcpkg builds it with the overlay port in ports/pffft. Without vcpkg, FetchContent gets the same
# commit. Keep the commit the same as REF in ports/pffft/portfile.cmake.
if(DC_LIB_dsp)
  find_package(pffft 1.3 CONFIG QUIET)
  add_library(dc_pffft INTERFACE)
  add_library(deckcast::pffft ALIAS dc_pffft)
  if(pffft_FOUND)
    target_link_libraries(dc_pffft INTERFACE PFFFT::PFFFT)
  else()
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "PFFFT not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    enable_language(C)
    # Only the single precision library, without install rules. The fork sets these with option(), so they
    # must be cache variables.
    set(PFFFT_USE_TYPE_FLOAT ON CACHE BOOL "PFFFT: single precision (dc_dsp uses it)")
    set(PFFFT_USE_TYPE_DOUBLE OFF CACHE BOOL "PFFFT: double precision (not used)")
    set(INSTALL_PFFFT OFF CACHE BOOL "PFFFT: install the library")
    set(PFFFT_USE_FFTPACK OFF CACHE BOOL "PFFFT: FFTPACK for its benchmarks (not used)")
    FetchContent_Declare(pffft
      GIT_REPOSITORY https://github.com/marton78/pffft.git
      GIT_TAG 74d3570c5f291814454447888ae6bcc4d986b4e3) # v1.3.2
    FetchContent_MakeAvailable(pffft)
    # The fork also defines PFFASTCONV and PFDSP. dc_dsp does not use them, so do not build them.
    set_target_properties(PFFASTCONV PFDSP PROPERTIES EXCLUDE_FROM_ALL ON)
    set_target_properties(PFFFT PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Third-party code: do not show its warnings.
    target_compile_options(PFFFT PRIVATE $<$<C_COMPILER_ID:MSVC>:/w> $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
    target_link_libraries(dc_pffft INTERFACE PFFFT::PFFFT)
  endif()
endif()

# xxHash (BSD-2-Clause): the XXH3 checksums of dc_base. dc_base uses the header only (XXH_INLINE_ALL). vcpkg
# installs it. Without vcpkg, FetchContent gets the source of version 0.8.3.
find_package(xxHash CONFIG QUIET)
add_library(dc_xxhash INTERFACE)
add_library(deckcast::xxhash ALIAS dc_xxhash)
if(xxHash_FOUND)
  target_link_libraries(dc_xxhash INTERFACE xxHash::xxhash)
else()
  if(NOT DC_FETCH_DEPS)
    message(FATAL_ERROR "xxHash not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
  endif()
  dc_declare_github(xxhash Cyan4973/xxHash e626a72bc2321cd320e953a0ccf1584cad60f363 # 0.8.3
    34e71c085636fbc1726482996d92719d0a16e6a6097970ecf2990a27b3821162
    SOURCE_SUBDIR do-not-build)
  FetchContent_MakeAvailable(xxhash)
  target_include_directories(dc_xxhash SYSTEM INTERFACE "${xxhash_SOURCE_DIR}")
endif()

# BLAKE3 (CC0 or Apache-2.0): the content hash of dc_assets, with SIMD code for x86 and Arm. vcpkg
# installs it. Without vcpkg, FetchContent gets version 1.8.2 and builds its C library.
if(DC_LIB_assets)
  # The BLAKE3 target asks for a C standard, so C must be on in this scope also with vcpkg.
  enable_language(C)
  find_package(BLAKE3 CONFIG QUIET)
  add_library(dc_blake3 INTERFACE)
  add_library(deckcast::blake3 ALIAS dc_blake3)
  if(BLAKE3_FOUND)
    target_link_libraries(dc_blake3 INTERFACE BLAKE3::blake3)
  else()
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "BLAKE3 not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    # A 32-bit build on an x86-64 host (linux-i686) must not use the x86-64 assembly.
    if(CMAKE_SIZEOF_VOID_P EQUAL 4 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
      set(BLAKE3_SIMD_TYPE "x86-intrinsics" CACHE STRING "The SIMD code of BLAKE3")
    endif()
    dc_declare_github(blake3 BLAKE3-team/BLAKE3 df610ddc3b93841ffc59a87e3da659a15910eb46 # 1.8.2
      3b5aab142e171a166eb530876d37eb70c4112ee3a0c9e18562f9c7401048dc2b
      SOURCE_SUBDIR c
      EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(blake3)
    set_target_properties(blake3 PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Third-party code: do not show its warnings.
    target_compile_options(blake3 PRIVATE $<$<C_COMPILER_ID:MSVC>:/w> $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
    target_link_libraries(dc_blake3 INTERFACE BLAKE3::blake3)
  endif()
endif()

# SQLite (public domain): the default database of dc_db. vcpkg installs it with FTS5 (full-text search).
# Without vcpkg, FetchContent downloads the amalgamation of version 3.53.4 and builds it as a static library.
# zlib (zlib licence): the gzip compression of the database archive of dc_db. vcpkg installs it. A
# build without vcpkg uses the zlib of the system (zlib1g-dev on Debian and Ubuntu; macOS has it).
# OpenSSL (Apache-2.0): its crypto library, for AES-256-GCM and random keys in dc_backup, and for encrypted
# DMG images in dc_fs (optional there), for the pairing of dc_client and for the tokens of dc_server. dc_net also uses
# its TLS library for encrypted WebSocket connections (optional). vcpkg installs it. A build without vcpkg uses the
# OpenSSL of the system (libssl-dev on Debian and Ubuntu).
if(DC_LIB_backup OR DC_LIB_fs OR DC_LIB_client OR DC_LIB_net OR DC_LIB_server)
  find_package(OpenSSL 3.0 QUIET)
endif()
if((DC_LIB_backup OR DC_LIB_client OR DC_LIB_server) AND NOT OpenSSL_FOUND)
  message(FATAL_ERROR "OpenSSL not found. Use a vcpkg preset, or install the OpenSSL development files.")
endif()
if(OpenSSL_FOUND)
  add_library(dc_openssl_crypto INTERFACE)
  add_library(deckcast::openssl_crypto ALIAS dc_openssl_crypto)
  target_link_libraries(dc_openssl_crypto INTERFACE OpenSSL::Crypto)
  add_library(dc_openssl_ssl INTERFACE)
  add_library(deckcast::openssl_ssl ALIAS dc_openssl_ssl)
  target_link_libraries(dc_openssl_ssl INTERFACE OpenSSL::SSL OpenSSL::Crypto)
endif()

# The Photo CD tests of dc_fs also use zlib to read their gzip vectors. Without zlib they skip.
if(DC_LIB_db OR DC_LIB_fs)
  find_package(ZLIB QUIET)
  if(NOT ZLIB_FOUND AND DC_LIB_db)
    message(FATAL_ERROR "zlib not found. Use a vcpkg preset, or install the zlib development files.")
  endif()
  if(ZLIB_FOUND)
    add_library(dc_zlib INTERFACE)
    add_library(deckcast::zlib ALIAS dc_zlib)
    target_link_libraries(dc_zlib INTERFACE ZLIB::ZLIB)
  endif()
endif()

# bzip2 (bzip2 licence), liblzma of XZ Utils (0BSD) and LZFSE (BSD-3-Clause): the bzip2, LZMA and LZFSE chunks
# of DMG images in dc_fs. vcpkg installs them. A build without vcpkg uses bzip2 and liblzma of the system
# (libbz2-dev and liblzma-dev on Debian and Ubuntu). For LZFSE, macOS uses its compression library, and other
# systems get the source of version 1.0 with FetchContent (DC_FETCH_DEPS). Without a library, the DMG reader
# gives unsupported for its chunks.
if(DC_LIB_fs)
  find_package(BZip2 QUIET)
  if(BZIP2_FOUND)
    add_library(dc_bzip2 INTERFACE)
    add_library(deckcast::bzip2 ALIAS dc_bzip2)
    target_link_libraries(dc_bzip2 INTERFACE BZip2::BZip2)
  endif()
  find_package(LibLZMA QUIET)
  if(LIBLZMA_FOUND)
    add_library(dc_lzma INTERFACE)
    add_library(deckcast::lzma ALIAS dc_lzma)
    target_link_libraries(dc_lzma INTERFACE LibLZMA::LibLZMA)
  endif()
  # zstd (BSD-3-Clause): the zstd blocks of SquashFS images in dc_fs. vcpkg installs it; a build without vcpkg uses
  # the system library (libzstd-dev on Debian and Ubuntu). Without it, zstd images give unsupported.
  find_package(zstd CONFIG QUIET)
  if(TARGET zstd::libzstd)
    set(_dc_zstd_target zstd::libzstd)
  elseif(TARGET zstd::libzstd_shared)
    set(_dc_zstd_target zstd::libzstd_shared)
  elseif(TARGET zstd::libzstd_static)
    set(_dc_zstd_target zstd::libzstd_static)
  else()
    find_path(DC_ZSTD_INCLUDE_DIR zstd.h)
    find_library(DC_ZSTD_LIBRARY NAMES zstd zstd_static libzstd)
  endif()
  if(_dc_zstd_target OR (DC_ZSTD_INCLUDE_DIR AND DC_ZSTD_LIBRARY))
    add_library(dc_zstd INTERFACE)
    add_library(deckcast::zstd ALIAS dc_zstd)
    if(_dc_zstd_target)
      target_link_libraries(dc_zstd INTERFACE ${_dc_zstd_target})
    else()
      target_include_directories(dc_zstd INTERFACE ${DC_ZSTD_INCLUDE_DIR})
      target_link_libraries(dc_zstd INTERFACE ${DC_ZSTD_LIBRARY})
    endif()
  endif()
  # libarchive (BSD-2-Clause): the archive formats of dc_fs (ZIP, 7z, RAR, TAR, CAB and more, see archive.hpp).
  # vcpkg installs it; a build without vcpkg uses the system library (libarchive-dev on Debian and Ubuntu). Without
  # it, dc_fs opens only the Macintosh archive formats.
  find_package(LibArchive QUIET)
  if(LibArchive_FOUND)
    add_library(dc_libarchive INTERFACE)
    add_library(deckcast::libarchive ALIAS dc_libarchive)
    target_link_libraries(dc_libarchive INTERFACE LibArchive::LibArchive)
  endif()
  find_path(DC_LZFSE_INCLUDE_DIR lzfse.h)
  find_library(DC_LZFSE_LIBRARY NAMES lzfse)
  if(DC_LZFSE_INCLUDE_DIR AND DC_LZFSE_LIBRARY)
    add_library(dc_lzfse INTERFACE)
    add_library(deckcast::lzfse ALIAS dc_lzfse)
    target_include_directories(dc_lzfse SYSTEM INTERFACE "${DC_LZFSE_INCLUDE_DIR}")
    target_link_libraries(dc_lzfse INTERFACE "${DC_LZFSE_LIBRARY}")
  elseif(APPLE)
    add_library(dc_lzfse INTERFACE)
    add_library(deckcast::lzfse ALIAS dc_lzfse)
    target_compile_definitions(dc_lzfse INTERFACE DC_LZFSE_APPLE=1)
    target_link_libraries(dc_lzfse INTERFACE compression)
  elseif(DC_FETCH_DEPS)
    dc_declare_github(lzfse lzfse/lzfse 88e2d2788b4021d0b2eb9fe2d97352ae9190f128 # lzfse-1.0
      6a0dabed625c0d4801252d24b16e3ea947ebb95d48ea242c856fd41fadee0ec1
      SOURCE_SUBDIR do-not-build)
    FetchContent_MakeAvailable(lzfse)
    enable_language(C)
    file(GLOB _dc_lzfse_sources "${lzfse_SOURCE_DIR}/src/lzfse_*.c" "${lzfse_SOURCE_DIR}/src/lzvn_*.c")
    list(FILTER _dc_lzfse_sources EXCLUDE REGEX "lzfse_main\\.c$")
    add_library(dc_lzfse_impl STATIC ${_dc_lzfse_sources})
    target_include_directories(dc_lzfse_impl SYSTEM PUBLIC "${lzfse_SOURCE_DIR}/src")
    set_target_properties(dc_lzfse_impl PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Third-party code: do not show its warnings.
    target_compile_options(dc_lzfse_impl PRIVATE $<$<C_COMPILER_ID:MSVC>:/w> $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
    add_library(dc_lzfse INTERFACE)
    add_library(deckcast::lzfse ALIAS dc_lzfse)
    target_link_libraries(dc_lzfse INTERFACE dc_lzfse_impl)
  endif()
endif()

if(DC_LIB_db)
  find_package(unofficial-sqlite3 CONFIG QUIET)
  add_library(dc_sqlite3 INTERFACE)
  add_library(deckcast::sqlite3 ALIAS dc_sqlite3)
  if(unofficial-sqlite3_FOUND)
    target_link_libraries(dc_sqlite3 INTERFACE unofficial::sqlite3::sqlite3)
  else()
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "SQLite not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    enable_language(C)
    FetchContent_Declare(sqlite3
      URL https://sqlite.org/2026/sqlite-amalgamation-3530400.zip
      URL_HASH SHA256=1e71ddf93849c6a6ecf58b827c0692073d2dd7ee40196158068f7b29f422e87d)
    FetchContent_MakeAvailable(sqlite3)
    add_library(dc_sqlite3_impl STATIC "${sqlite3_SOURCE_DIR}/sqlite3.c")
    target_include_directories(dc_sqlite3_impl SYSTEM PUBLIC "${sqlite3_SOURCE_DIR}")
    target_compile_definitions(dc_sqlite3_impl PRIVATE SQLITE_THREADSAFE=1 SQLITE_DQS=0 SQLITE_OMIT_LOAD_EXTENSION SQLITE_ENABLE_FTS5)
    target_link_libraries(dc_sqlite3_impl PUBLIC Threads::Threads)
    if(UNIX AND NOT APPLE)
      target_link_libraries(dc_sqlite3_impl PUBLIC m)
    endif()
    target_link_libraries(dc_sqlite3 INTERFACE dc_sqlite3_impl)
  endif()
endif()

# The clients of the server back ends of dc_db. Each one is optional and OFF by default.
# vcpkg installs them with the manifest features "mysql", "postgresql" and "sqlserver".
# Without vcpkg, CMake finds the system packages (on Debian and Ubuntu: libmariadb-dev, libpq-dev, unixodbc-dev).
if(DC_LIB_db AND DC_WITH_MYSQL)
  # MariaDB Connector/C (LGPL-2.1). It connects to MariaDB and MySQL servers.
  add_library(dc_mariadb INTERFACE)
  add_library(deckcast::mariadb ALIAS dc_mariadb)
  find_package(unofficial-libmariadb CONFIG QUIET)
  if(unofficial-libmariadb_FOUND)
    target_link_libraries(dc_mariadb INTERFACE unofficial::libmariadb)
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(DC_MARIADB QUIET IMPORTED_TARGET libmariadb)
    endif()
    if(NOT DC_MARIADB_FOUND)
      message(FATAL_ERROR "MariaDB Connector/C not found. Use a vcpkg preset with the \"mysql\" feature, "
                          "install libmariadb-dev, or set DC_WITH_MYSQL=OFF.")
    endif()
    target_link_libraries(dc_mariadb INTERFACE PkgConfig::DC_MARIADB)
  endif()
endif()

if(DC_LIB_db AND DC_WITH_POSTGRESQL)
  # libpq (PostgreSQL licence, permissive).
  find_package(PostgreSQL QUIET)
  if(NOT PostgreSQL_FOUND)
    message(FATAL_ERROR "libpq not found. Use a vcpkg preset with the \"postgresql\" feature, "
                        "install libpq-dev, or set DC_WITH_POSTGRESQL=OFF.")
  endif()
  add_library(dc_libpq INTERFACE)
  add_library(deckcast::libpq ALIAS dc_libpq)
  target_link_libraries(dc_libpq INTERFACE PostgreSQL::PostgreSQL)
endif()

if(DC_LIB_db AND DC_WITH_SQLSERVER)
  # ODBC: the Windows driver manager, or unixODBC (LGPL-2.1) on Linux and macOS. The SQL Server driver
  # itself (Microsoft ODBC Driver 18, or FreeTDS) is installed on the computer, not linked.
  add_library(dc_odbc INTERFACE)
  add_library(deckcast::odbc ALIAS dc_odbc)
  if(WIN32)
    target_link_libraries(dc_odbc INTERFACE odbc32)
  else()
    find_package(unofficial-unixodbc CONFIG QUIET)
    if(unofficial-unixodbc_FOUND)
      target_link_libraries(dc_odbc INTERFACE unofficial::unixodbc::odbc)
    else()
      find_package(ODBC QUIET)
      if(NOT ODBC_FOUND)
        message(FATAL_ERROR "ODBC not found. Use a vcpkg preset with the \"sqlserver\" feature, "
                            "install unixodbc-dev, or set DC_WITH_SQLSERVER=OFF.")
      endif()
      target_link_libraries(dc_odbc INTERFACE ODBC::ODBC)
    endif()
  endif()
endif()

# libcurl (curl licence, MIT-style): the HTTP client of dc_net. vcpkg installs it. Other builds use
# the system package, for example libcurl4-openssl-dev on Debian and Ubuntu. FetchContent does not
# build it, because it needs a TLS library.
if(DC_LIB_net)
  find_package(CURL QUIET)
  if(NOT CURL_FOUND)
    message(FATAL_ERROR "libcurl not found. Use a vcpkg preset, install the libcurl development package, "
                        "or set DC_WITH_NET=OFF.")
  endif()
endif()

# Drogon (MIT): the web server of dc_server, only with DC_WITH_SERVER. vcpkg installs it. Other builds use the system
# package, for example libdrogon-dev on Debian and Ubuntu. The targets are global, so that a program that uses core can
# link them too.
if(DC_LIB_server AND DC_WITH_SERVER)
  find_package(Drogon CONFIG QUIET GLOBAL)
  if(NOT Drogon_FOUND)
    message(FATAL_ERROR "Drogon not found. Use a vcpkg preset, install the Drogon development package, "
                        "or set DC_WITH_SERVER=OFF.")
  endif()
endif()

# Libraries of the dc_ui toolkit.
if(DC_LIB_ui)
  # ThorVG (MIT): 2D vector drawing. Always built from source; see cmake/ThorVG.cmake for the reason.
  include(ThorVG)

  # AccessKit (MIT or Apache-2.0): the screen reader adapters. Prebuilt; see cmake/AccessKit.cmake.
  include(AccessKit)

  # FreeType (FreeType Licence): font files and glyph outlines. vcpkg installs it. Without vcpkg,
  # FetchContent downloads version 2.13.3 and builds it without its optional libraries.
  find_package(Freetype QUIET)
  if(NOT Freetype_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "FreeType not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    dc_declare_github(freetype freetype/freetype 42608f77f20749dd6ddc9e0536788eaad70ea4b5 # VER-2-13-3
      68ce87bb59ea209eb7350f41a94a27519ce16b37011b475a1e62d4abee154b66)
    FetchContent_MakeAvailable(freetype)
    if(NOT TARGET Freetype::Freetype)
      add_library(Freetype::Freetype ALIAS freetype)
    endif()
  endif()

  # HarfBuzz (MIT): text shaping. vcpkg installs it. Without vcpkg, FetchContent downloads version
  # 11.5.1 and builds only the shaper; dc_ui gives it the font data, so it does not need FreeType.
  find_package(harfbuzz CONFIG QUIET)
  if(NOT harfbuzz_FOUND)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "HarfBuzz not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    set(HB_HAVE_FREETYPE OFF CACHE BOOL "" FORCE)
    set(HB_BUILD_SUBSET OFF CACHE BOOL "" FORCE)
    set(HB_BUILD_UTILS OFF CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    dc_declare_github(harfbuzz harfbuzz/harfbuzz 7497c4147469fd4102a7229222586ad5c743c5a1 # 11.5.1
      6af13e0f154d52a60328a278de00cab26277a616958173a129d91d8f2e8e0284)
    FetchContent_MakeAvailable(harfbuzz)
    if(NOT TARGET harfbuzz::harfbuzz)
      add_library(harfbuzz::harfbuzz ALIAS harfbuzz)
    endif()
  endif()

  # stb_image and stb_image_write (public domain or MIT): PNG files for the golden-image tests.
  # vcpkg installs them. Without vcpkg, FetchContent downloads a pinned commit.
  find_path(DC_STB_INCLUDE_DIR stb_image_write.h)
  if(NOT DC_STB_INCLUDE_DIR)
    if(NOT DC_FETCH_DEPS)
      message(FATAL_ERROR "stb not found. Use a vcpkg preset, or set DC_FETCH_DEPS=ON.")
    endif()
    dc_declare_github(stb nothings/stb 6b5799bae8a1fe3792691ef4b72ae26434c3e799
      87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
      SOURCE_SUBDIR do-not-add-subdirectory)
    FetchContent_MakeAvailable(stb)
    set(DC_STB_INCLUDE_DIR "${stb_SOURCE_DIR}" CACHE PATH "The folder of stb_image_write.h" FORCE)
  endif()
  add_library(dc_stb INTERFACE)
  add_library(deckcast::stb ALIAS dc_stb)
  target_include_directories(dc_stb SYSTEM INTERFACE "${DC_STB_INCLUDE_DIR}")
endif()

# ONNX Runtime (MIT): the inference engine of dc_stems. A package that CMake can find
# (find_package(onnxruntime), for example from a system install or a vcpkg overlay) is used first.
# Otherwise CMake downloads the pinned release package of Microsoft for the target platform. The
# vcpkg port builds ONNX Runtime from source, which takes hours, so the presets do not use it.
# The release packages do not include 32-bit Windows or Intel macOS (from 1.32): give those builds
# onnxruntime_DIR, or DC_ONNXRUNTIME_ROOT, the folder of an ONNX Runtime package with include/ and lib/.
if(DC_LIB_stems)
  set(DC_ONNXRUNTIME_VERSION "1.32.0")
  set(DC_ONNXRUNTIME_ROOT "" CACHE PATH "The folder of an ONNX Runtime package (include/ and lib/). Empty: find or download it.")
  add_library(dc_onnxruntime INTERFACE)
  add_library(deckcast::onnxruntime ALIAS dc_onnxruntime)
  if(NOT DC_ONNXRUNTIME_ROOT)
    find_package(onnxruntime CONFIG QUIET)
  endif()
  if(onnxruntime_FOUND AND TARGET onnxruntime::onnxruntime)
    target_link_libraries(dc_onnxruntime INTERFACE onnxruntime::onnxruntime)
    message(STATUS "dc_stems: ONNX Runtime from ${onnxruntime_DIR}")
  else()
    if(NOT DC_ONNXRUNTIME_ROOT)
      # The release package for the target. The hashes are those of the files of release v1.32.0.
      string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _dc_cpu)
      if(APPLE AND CMAKE_OSX_ARCHITECTURES)
        set(_dc_cpu "${CMAKE_OSX_ARCHITECTURES}")
      endif()
      if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND _dc_cpu MATCHES "^(amd64|x86_64)$")
        set(_dc_ort_file "onnxruntime-win-x64-${DC_ONNXRUNTIME_VERSION}.zip")
        set(_dc_ort_hash "aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127")
      elseif(WIN32 AND _dc_cpu MATCHES "^(arm64|aarch64)$")
        set(_dc_ort_file "onnxruntime-win-arm64-${DC_ONNXRUNTIME_VERSION}.zip")
        set(_dc_ort_hash "5eacf4eb3bee0cc99e280ddef563c90c561de61b1e08809fe648922326e3ce50")
      elseif(APPLE AND _dc_cpu STREQUAL "arm64")
        set(_dc_ort_file "onnxruntime-osx-arm64-${DC_ONNXRUNTIME_VERSION}.tgz")
        set(_dc_ort_hash "8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043")
      elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND _dc_cpu MATCHES "^(x86_64|amd64)$")
        set(_dc_ort_file "onnxruntime-linux-x64-${DC_ONNXRUNTIME_VERSION}.tgz")
        set(_dc_ort_hash "bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503")
      elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND _dc_cpu MATCHES "^(aarch64|arm64)$")
        set(_dc_ort_file "onnxruntime-linux-aarch64-${DC_ONNXRUNTIME_VERSION}.tgz")
        set(_dc_ort_hash "81a46251dd90da4122f4b9ceb4433f836fbc79ee1eddffca7c09033af81a1939")
      else()
        message(FATAL_ERROR "DC_WITH_STEMS: ONNX Runtime ${DC_ONNXRUNTIME_VERSION} has no release package for "
                            "${CMAKE_SYSTEM_NAME} ${_dc_cpu} (${CMAKE_SIZEOF_VOID_P}-byte pointers). Set DC_ONNXRUNTIME_ROOT "
                            "to an ONNX Runtime build, or set DC_WITH_STEMS=OFF.")
      endif()
      FetchContent_Declare(onnxruntime
        URL "https://github.com/microsoft/onnxruntime/releases/download/v${DC_ONNXRUNTIME_VERSION}/${_dc_ort_file}"
        URL_HASH SHA256=${_dc_ort_hash}
        SOURCE_SUBDIR do-not-add-subdirectory)
      FetchContent_MakeAvailable(onnxruntime)
      set(_dc_ort_root "${onnxruntime_SOURCE_DIR}")
    else()
      set(_dc_ort_root "${DC_ONNXRUNTIME_ROOT}")
    endif()
    # The CMake files in the release packages point to folders that do not exist (lib64 and
    # include/onnxruntime), so this file makes the imported target itself.
    find_path(DC_ONNXRUNTIME_INCLUDE_DIR onnxruntime_cxx_api.h
      PATHS "${_dc_ort_root}/include" "${_dc_ort_root}/include/onnxruntime" NO_DEFAULT_PATH NO_CACHE)
    if(WIN32)
      find_file(_dc_ort_dll onnxruntime.dll PATHS "${_dc_ort_root}/lib" "${_dc_ort_root}/bin" NO_DEFAULT_PATH NO_CACHE)
      find_file(_dc_ort_implib onnxruntime.lib PATHS "${_dc_ort_root}/lib" NO_DEFAULT_PATH NO_CACHE)
      set(_dc_ort_lib "${_dc_ort_dll}")
    else()
      find_library(_dc_ort_lib onnxruntime PATHS "${_dc_ort_root}/lib" "${_dc_ort_root}/lib64" NO_DEFAULT_PATH NO_CACHE)
    endif()
    if(NOT DC_ONNXRUNTIME_INCLUDE_DIR OR NOT _dc_ort_lib OR (WIN32 AND NOT _dc_ort_implib))
      message(FATAL_ERROR "DC_WITH_STEMS: no ONNX Runtime headers and library in ${_dc_ort_root}.")
    endif()
    add_library(dc_onnxruntime_shared SHARED IMPORTED GLOBAL)
    set_target_properties(dc_onnxruntime_shared PROPERTIES
      IMPORTED_LOCATION "${_dc_ort_lib}"
      INTERFACE_INCLUDE_DIRECTORIES "${DC_ONNXRUNTIME_INCLUDE_DIR}")
    if(WIN32)
      set_target_properties(dc_onnxruntime_shared PROPERTIES IMPORTED_IMPLIB "${_dc_ort_implib}")
    endif()
    target_link_libraries(dc_onnxruntime INTERFACE dc_onnxruntime_shared)
    message(STATUS "dc_stems: ONNX Runtime from ${_dc_ort_root}")
  endif()
endif()
