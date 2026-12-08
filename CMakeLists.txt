# SPDX-License-Identifier: GPL-3.0-or-later
# Top-level build file for the DeckCast core libraries.
cmake_minimum_required(VERSION 3.25)

project(deckcast-core
  VERSION 0.1.0
  DESCRIPTION "Shared libraries for the DeckCast suite"
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DC_BUILD_TESTS "Build the GoogleTest executables" ON)
option(DC_BUILD_UI "Build the dc_ui toolkit" ON)
option(DC_WITH_LINK "Build Ableton Link support (GPL-only, not in the commercial build)" OFF)
option(DC_WITH_STEMS "Build AI stem separation (ONNX Runtime)" OFF)
option(DC_WITH_ASIO "Build the ASIO audio backend" OFF)
option(DC_WITH_FFMPEG "Build dc_media (FFmpeg decode and encode)" ON)
option(DC_WITH_NET "Build dc_net (HTTP with libcurl and metadata lookups)" ON)
option(DC_WITH_MYSQL "Build the MySQL and MariaDB back end of dc_db (MariaDB Connector/C)" OFF)
option(DC_WITH_POSTGRESQL "Build the PostgreSQL back end of dc_db (libpq)" OFF)
option(DC_WITH_SQLSERVER "Build the SQL Server back end of dc_db (ODBC)" OFF)
option(DC_WITH_FIREBIRD "Build the Firebird back end of dc_db (loads fbclient at run time)" OFF)
option(DC_BUILD_BENCHMARKS "Build the Google Benchmark executables" OFF)
option(DC_BUILD_EXAMPLES "Build the example programs" ON)
option(DC_FETCH_DEPS "Download missing dependencies with FetchContent (for builds without vcpkg)" OFF)
option(DC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Warnings)
include(Dependencies)
include(DeckcastLibrary)

if(DC_BUILD_TESTS)
  enable_testing()
  include(GoogleTest)
endif()

if(DC_BUILD_TESTS)
  add_subdirectory(libs/testing)
endif()
add_subdirectory(libs/base)
add_subdirectory(libs/dsp)
add_subdirectory(libs/formats)
if(DC_WITH_FFMPEG)
  add_subdirectory(libs/media)
endif()
add_subdirectory(libs/audio)
add_subdirectory(libs/db)
add_subdirectory(libs/tags)
add_subdirectory(libs/library)
add_subdirectory(libs/analysis)
add_subdirectory(libs/cd)
add_subdirectory(libs/mastering)
if(DC_WITH_NET)
  add_subdirectory(libs/net)
endif()

if(DC_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()
