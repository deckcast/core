// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/fingerprint.hpp>
#include <deckcast/analysis/track.hpp>
#include <deckcast/analysis/waveform.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s64;
using dc::usize;

namespace {

constexpr f64 rate = 44100.0;

/// Makes 10 s of interleaved stereo audio with several tones.
std::vector<f32> make_audio() {
    const auto frames = static_cast<usize>(10.0 * rate);
    std::vector<f32> audio(frames * 2);
    for (usize f = 0; f < frames; ++f) {
        const f64 t = static_cast<f64>(f) / rate;
        const auto v = static_cast<f32>(0.3 * std::sin(2.0 * 3.14159265 * 60.0 * t) +
                                        0.2 * std::sin(2.0 * 3.14159265 * 1000.0 * t) +
                                        0.1 * std::sin(2.0 * 3.14159265 * 7000.0 * t));
        audio[f * 2] = v;
        audio[f * 2 + 1] = -v;
    }
    return audio;
}

/// Analyses 10 s of stereo audio with the options of the argument: 0 is all (with the vocals and
/// the suggestions), 1 is loudness without true peak, 2 is waveform only, 3 is tempo only, 4 is
/// key only and 5 is vocals only.
void BM_TrackAnalysis(benchmark::State& state) {
    const auto audio = make_audio();
    dc::analysis::TrackAnalysisOptions options;
    const auto mode = state.range(0);
    options.true_peak = mode == 0;
    options.loudness = mode == 0 || mode == 1;
    options.waveform = mode == 0 || mode == 2;
    options.tempo = mode == 0 || mode == 3;
    options.key = mode == 0 || mode == 4;
    options.vocals = mode == 0 || mode == 5;
    options.suggestions = mode == 0;
    for (auto _ : state) {
        auto analyzer = dc::analysis::TrackAnalyzer::create(rate, 2, options);
        for (usize at = 0; at < audio.size(); at += 8192) {
            analyzer.value().add(std::span<const f32>(audio).subspan(at, std::min<usize>(8192, audio.size() - at)));
        }
        benchmark::DoNotOptimize(analyzer.value().finish());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(audio.size() / 2));
}
BENCHMARK(BM_TrackAnalysis)->DenseRange(0, 5)->Unit(benchmark::kMillisecond);

/// Encodes a waveform of 5 minutes (30000 bins).
void BM_EncodeWaveform(benchmark::State& state) {
    dc::analysis::Waveform w;
    w.sample_rate = rate;
    w.frames_per_bin = 441.0;
    w.bins.resize(30000, {-0.5F, 0.5F, 0.3F, 0.2F, 0.1F, 0.05F});
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::analysis::encode_waveform(w));
    }
    state.SetItemsProcessed(state.iterations() * 30000);
}
BENCHMARK(BM_EncodeWaveform);

/// Makes a 1000-bin overview of a waveform of 5 minutes.
void BM_WaveformOverview(benchmark::State& state) {
    dc::analysis::Waveform w;
    w.sample_rate = rate;
    w.frames_per_bin = 441.0;
    w.bins.resize(30000, {-0.5F, 0.5F, 0.3F, 0.2F, 0.1F, 0.05F});
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::analysis::overview(w, 1000));
    }
}
BENCHMARK(BM_WaveformOverview);

/// Makes the fingerprint of 10 s of stereo audio at 44.1 kHz, as the guest drive catalog does for each
/// song (it reads up to 120 s).
void BM_FingerprintAudio(benchmark::State& state) {
    if (!dc::analysis::has_fingerprints()) {
        state.SkipWithMessage("This build has no Chromaprint");
        return;
    }
    dc::formats::PcmAudio pcm;
    pcm.sample_rate = static_cast<dc::u32>(rate);
    pcm.channels = 2;
    pcm.samples = make_audio();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::analysis::fingerprint_audio(pcm));
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(pcm.samples.size() / 2));
}
BENCHMARK(BM_FingerprintAudio)->Unit(benchmark::kMillisecond);

}  // namespace
