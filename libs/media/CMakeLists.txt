# SPDX-License-Identifier: GPL-3.0-or-later
# dc_media: decode and encode audio files with FFmpeg, an encode queue, the DVD-Video encode, and the video decode for playback.

dc_add_library(media
  SOURCES
    src/decoder.cpp
    src/dvd_video.cpp
    src/encode_queue.cpp
    src/encoder.cpp
    src/frame_decoder.cpp
    src/video_reader.cpp
    src/video_writer.cpp
  DEPS
    deckcast::base
    deckcast::formats
  PRIVATE_DEPS
    deckcast::ffmpeg
  TESTS
    tests/decoder_test.cpp
    tests/dvd_video_test.cpp
    tests/encode_queue_test.cpp
    tests/encoder_test.cpp
    tests/video_reader_test.cpp
    tests/video_writer_test.cpp
  BENCHMARKS
    bench/media_bench.cpp)
