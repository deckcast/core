# SPDX-License-Identifier: GPL-3.0-or-later
# dc_media: decode and encode audio files with FFmpeg, and an encode queue.

dc_add_library(media
  SOURCES
    src/decoder.cpp
    src/encode_queue.cpp
    src/encoder.cpp
  DEPS
    deckcast::base
    deckcast::formats
  PRIVATE_DEPS
    deckcast::ffmpeg
  TESTS
    tests/decoder_test.cpp
    tests/encode_queue_test.cpp
    tests/encoder_test.cpp
  BENCHMARKS
    bench/media_bench.cpp)
