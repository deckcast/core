# SPDX-License-Identifier: GPL-3.0-or-later
# dc_formats: WAV, AIFF, DSF, DSDIFF, MPEG audio frame headers, CUE sheets, DPM files, M3U8 playlists, CD+G packs, CD-i image codings,
# OS-9 modules, MIDI SysEx files, E-mu E4 banks, SP-12 disks and Ensoniq instruments.

dc_add_library(formats
  SOURCES
    src/aiff.cpp
    src/byte_io.cpp
    src/cdg.cpp
    src/cdi_image.cpp
    src/cue.cpp
    src/dpm.cpp
    src/dsd.cpp
    src/emu_bank.cpp
    src/ensoniq_instrument.cpp
    src/akai_sample.cpp
    src/sp12.cpp
    src/m3u.cpp
    src/mpeg_audio.cpp
    src/os9_module.cpp
    src/pcm.cpp
    src/sample_codec.cpp
    src/sysex.cpp
    src/synth_sysex.cpp
    src/wav.cpp
  DEPS
    deckcast::base
  TESTS
    tests/aiff_test.cpp
    tests/cdg_test.cpp
    tests/cdi_image_test.cpp
    tests/cue_test.cpp
    tests/dpm_test.cpp
    tests/dsd_test.cpp
    tests/emu_bank_test.cpp
    tests/ensoniq_instrument_test.cpp
    tests/akai_sample_test.cpp
    tests/sp12_test.cpp
    tests/m3u_test.cpp
    tests/mpeg_audio_test.cpp
    tests/os9_test.cpp
    tests/pcm_test.cpp
    tests/sysex_test.cpp
    tests/synth_sysex_test.cpp
    tests/wav_test.cpp
  BENCHMARKS
    bench/formats_bench.cpp)
