# SPDX-License-Identifier: GPL-3.0-or-later
# dc_stems: AI stem separation (HT-Demucs and MDX-Net) with ONNX Runtime. Built with DC_WITH_STEMS=ON.

dc_add_library(stems
  SOURCES
    src/demucs.cpp
    src/mdx.cpp
    src/models.cpp
    src/onnx_model.cpp
    src/spectrogram.cpp
    src/stems.cpp
  DEPS
    deckcast::base
    deckcast::dsp
  PRIVATE_DEPS
    deckcast::onnxruntime
  TESTS
    tests/models_test.cpp
    tests/separator_test.cpp
    tests/spectrogram_test.cpp
    tests/stems_test.cpp
  TEST_DEPS
    nlohmann_json::nlohmann_json
  BENCHMARKS
    bench/stems_bench.cpp)

# The model download uses dc_net (libcurl) when the build has it.
if(TARGET dc_net)
  target_link_libraries(dc_stems PRIVATE deckcast::net)
  target_compile_definitions(dc_stems PRIVATE DC_STEMS_HAS_NET)
endif()

# The tests and the benchmarks read the small test models in tests/models.
set(_dc_stems_models "${CMAKE_CURRENT_SOURCE_DIR}/tests/models")
if(WIN32)
  # The programs copy the same DLLs to the same folder when they link, and Windows refuses two copies at one time.
  # A Ninja pool of one job links them one after the other.
  set_property(GLOBAL APPEND PROPERTY JOB_POOLS dc_stems_link=1)
endif()
foreach(_dc_target IN ITEMS dc_stems_tests dc_stems_bench)
  if(TARGET ${_dc_target})
    target_compile_definitions(${_dc_target} PRIVATE DC_STEMS_TEST_MODELS="${_dc_stems_models}"
                                                      DC_STEMS_MODELS_JSON="${PROJECT_SOURCE_DIR}/tools/stems/models.json")
    # Windows finds a DLL only next to the program or on PATH. Copy onnxruntime.dll before the link,
    # so that it is there when gtest_discover_tests runs the program after the link. Windows can have an
    # onnxruntime.dll of another version in System32, which the program must not load.
    if(WIN32)
      add_custom_command(TARGET ${_dc_target} PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:${_dc_target}> $<TARGET_FILE_DIR:${_dc_target}>
        COMMAND_EXPAND_LISTS)
      set_target_properties(${_dc_target} PROPERTIES JOB_POOL_LINK dc_stems_link)
    endif()
  endif()
endforeach()
