// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/encode_queue.hpp>

#include <deckcast/base/types.hpp>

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
