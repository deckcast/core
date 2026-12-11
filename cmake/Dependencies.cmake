# SPDX-License-Identifier: GPL-3.0-or-later
# Finds third-party libraries. vcpkg supplies them in normal builds.
# With DC_FETCH_DEPS=ON, FetchContent downloads a missing library instead.

include(FetchContent)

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
    FetchContent_Declare(benchmark
      GIT_REPOSITORY https://github.com/google/benchmark.git
      GIT_TAG 192ef10025eb2c4cdd392bc502f0c852196baa48 # v1.9.5
      GIT_SHALLOW FALSE)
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
      pkg_check_modules(DC_FFMPEG QUIET IMPORTED_TARGET libavformat libavcodec libswresample libavutil)
    endif()
    if(NOT DC_FFMPEG_FOUND)
      message(FATAL_ERROR "FFmpeg not found. Use a vcpkg preset, install the FFmpeg development packages "
                          "(libavformat, libavcodec, libswresample, libavutil), or set DC_WITH_FFMPEG=OFF.")
    endif()
    target_link_libraries(dc_ffmpeg INTERFACE PkgConfig::DC_FFMPEG)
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
    FetchContent_Declare(miniaudio
      GIT_REPOSITORY https://github.com/mackron/miniaudio.git
      GIT_TAG 9634bedb5b5a2ca38c1ee7108a9358a4e233f14d # 0.11.25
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
    FetchContent_Declare(libebur128
      GIT_REPOSITORY https://github.com/jiixyj/libebur128.git
      GIT_TAG 67b33abe1558160ed76ada1322329b0e9e058b02 # v1.2.6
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

# PFFFT (BSD-like FFTPACK licence): the FFT of dc_dsp, with SSE and NEON code. The source of version 1.0.0
# is in ports/pffft/src, because its Bitbucket repository is deactivated. vcpkg builds it with the overlay
# port in ports/pffft. Without vcpkg, the build compiles the same file as a static library.
if(DC_LIB_dsp)
  find_package(pffft CONFIG QUIET)
  find_path(DC_PFFFT_INCLUDE_DIR pffft.h PATH_SUFFIXES pffft)
  add_library(dc_pffft INTERFACE)
  add_library(deckcast::pffft ALIAS dc_pffft)
  if(pffft_FOUND AND DC_PFFFT_INCLUDE_DIR)
    target_include_directories(dc_pffft SYSTEM INTERFACE "${DC_PFFFT_INCLUDE_DIR}")
    target_link_libraries(dc_pffft INTERFACE pffft::pffft)
  else()
    enable_language(C)
    set(pffft_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../ports/pffft/src")
    add_library(dc_pffft_impl STATIC "${pffft_SOURCE_DIR}/pffft.c")
    target_include_directories(dc_pffft_impl SYSTEM PUBLIC "${pffft_SOURCE_DIR}")
    target_compile_definitions(dc_pffft_impl PRIVATE $<$<C_COMPILER_ID:MSVC>:_USE_MATH_DEFINES>)
    set_target_properties(dc_pffft_impl PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Third-party code: do not show its warnings.
    target_compile_options(dc_pffft_impl PRIVATE $<$<C_COMPILER_ID:MSVC>:/w> $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
    target_link_libraries(dc_pffft INTERFACE dc_pffft_impl)
  endif()
  if(UNIX)
    target_link_libraries(dc_pffft INTERFACE m)
  endif()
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
    FetchContent_Declare(blake3
      GIT_REPOSITORY https://github.com/BLAKE3-team/BLAKE3.git
      GIT_TAG df610ddc3b93841ffc59a87e3da659a15910eb46 # 1.8.2
      GIT_SHALLOW FALSE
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
# OpenSSL (Apache-2.0): only its crypto library, for AES-256-GCM and random keys in dc_backup. vcpkg
# installs it. A build without vcpkg uses the OpenSSL of the system (libssl-dev on Debian and Ubuntu).
if(DC_LIB_backup)
  find_package(OpenSSL 3.0 QUIET COMPONENTS Crypto)
  if(NOT OpenSSL_FOUND)
    message(FATAL_ERROR "OpenSSL not found. Use a vcpkg preset, or install the OpenSSL development files.")
  endif()
  add_library(dc_openssl_crypto INTERFACE)
  add_library(deckcast::openssl_crypto ALIAS dc_openssl_crypto)
  target_link_libraries(dc_openssl_crypto INTERFACE OpenSSL::Crypto)
endif()

if(DC_LIB_db)
  find_package(ZLIB QUIET)
  if(NOT ZLIB_FOUND)
    message(FATAL_ERROR "zlib not found. Use a vcpkg preset, or install the zlib development files.")
  endif()
  add_library(dc_zlib INTERFACE)
  add_library(deckcast::zlib ALIAS dc_zlib)
  target_link_libraries(dc_zlib INTERFACE ZLIB::ZLIB)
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
    FetchContent_Declare(freetype
      GIT_REPOSITORY https://github.com/freetype/freetype.git
      GIT_TAG 42608f77f20749dd6ddc9e0536788eaad70ea4b5 # VER-2-13-3
      GIT_SHALLOW FALSE)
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
    FetchContent_Declare(harfbuzz
      GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
      GIT_TAG 7497c4147469fd4102a7229222586ad5c743c5a1 # 11.5.1
      GIT_SHALLOW FALSE)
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
    FetchContent_Declare(stb
      GIT_REPOSITORY https://github.com/nothings/stb.git
      GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799
      GIT_SHALLOW FALSE
      SOURCE_SUBDIR do-not-add-subdirectory)
    FetchContent_MakeAvailable(stb)
    set(DC_STB_INCLUDE_DIR "${stb_SOURCE_DIR}" CACHE PATH "The folder of stb_image_write.h" FORCE)
  endif()
  add_library(dc_stb INTERFACE)
  add_library(deckcast::stb ALIAS dc_stb)
  target_include_directories(dc_stb SYSTEM INTERFACE "${DC_STB_INCLUDE_DIR}")
endif()
