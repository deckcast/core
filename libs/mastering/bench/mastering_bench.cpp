// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/mastering/mastering.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <cstdint>

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

/// Measures the whole chain (three-band compressor, loudness target, limiter, dither) on 10 s of
/// stereo audio at 44.1 kHz.
void BM_MasterTrack(benchmark::State& state) {
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(441000 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.1F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.0123));
    }
    dc::mastering::MasteringSettings settings;
    settings.multiband = dc::dsp::MultibandSettings{};
    for (auto _ : state) {
        auto out = dc::mastering::master_track(audio, settings);
        benchmark::DoNotOptimize(out.ok());
    }
    state.SetItemsProcessed(state.iterations() * 441000);
}
BENCHMARK(BM_MasterTrack)->Unit(benchmark::kMillisecond);

}  // namespace
