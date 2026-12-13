// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/encode_queue.hpp>

#include <deckcast/base/types.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/media/decoder.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <system_error>

using dc::f32;
using dc::f64;
using dc::s16;
using dc::s64;
using dc::usize;

namespace {

/// Gives 10 s of stereo audio, as one track of a rip.
std::shared_ptr<const dc::formats::PcmAudio> make_track() {
    auto audio = std::make_shared<dc::formats::PcmAudio>();
    constexpr usize frames = 441000;
    audio->samples.reserve(frames * 2);
    for (usize f = 0; f < frames; ++f) {
        const f64 t = static_cast<f64>(f) / 44100.0;
        audio->samples.push_back(static_cast<f32>(0.4 * std::sin(2.0 * std::numbers::pi * 440.0 * t)));
        audio->samples.push_back(static_cast<f32>(0.3 * std::sin(2.0 * std::numbers::pi * 660.0 * t)));
    }
    return audio;
}

/// Measures an EncodeQueue that encodes 8 tracks of 10 s to FLAC. The argument is the thread count.
void BM_EncodeQueueFlac(benchmark::State& state) {
    const auto track = make_track();
    const auto dir = std::filesystem::temp_directory_path() / "dc_media_bench";
    std::filesystem::create_directories(dir);
    for (auto _ : state) {
        dc::media::EncodeQueue queue(static_cast<usize>(state.range(0)));
        for (int i = 0; i < 8; ++i) {
            dc::media::EncodeJob job;
            job.input = track;
            job.output = dir / ("track" + std::to_string(i) + ".flac");
            job.overwrite = true;
            queue.submit(std::move(job));
        }
        queue.wait_all();
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 8 *
                            static_cast<s64>(track->samples.size() * sizeof(s16)));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
BENCHMARK(BM_EncodeQueueFlac)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond)->UseRealTime();

}  // namespace

namespace {

/// Decodes a whole decoder in blocks of 4096 frames and gives the number of frames.
dc::s64 decode_all(dc::media::Decoder& decoder) {
    std::vector<f32> block(4096 * 2);
    dc::s64 frames = 0;
    for (;;) {
        auto got = decoder.read(block);
        if (!got || got.value() == 0) {
            return frames;
        }
        frames += static_cast<dc::s64>(got.value());
    }
}

/// Writes the 10 s test track as a 16-bit WAV file and gives its path.
std::filesystem::path write_track_wav() {
    const auto path = std::filesystem::temp_directory_path() / "dc_media_bench_memory.wav";
    (void)dc::formats::write_wav(path, *make_track(), dc::formats::SampleFormat::int16);
    return path;
}

}  // namespace

/// Opens and decodes 10 s of WAV from a file. The reference for BM_DecodeMemory.
void BM_DecodeFile(benchmark::State& state) {
    const auto path = write_track_wav();
    for (auto _ : state) {
        auto decoder = dc::media::Decoder::open(path);
        benchmark::DoNotOptimize(decode_all(*decoder.value()));
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
BENCHMARK(BM_DecodeFile)->Unit(benchmark::kMillisecond);

/// Opens and decodes 10 s of WAV from bytes in memory, as a deck does for a track from a removable
/// drive. It must not be slower than BM_DecodeFile.
void BM_DecodeMemory(benchmark::State& state) {
    const auto path = write_track_wav();
    const auto bytes = dc::read_file_bytes(path).value();
    for (auto _ : state) {
        auto decoder = dc::media::Decoder::open_memory(bytes, "track.wav");
        benchmark::DoNotOptimize(decode_all(*decoder.value()));
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
BENCHMARK(BM_DecodeMemory)->Unit(benchmark::kMillisecond);
