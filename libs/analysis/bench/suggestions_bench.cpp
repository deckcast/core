// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/beat_match.hpp>
#include <deckcast/analysis/cue_points.hpp>
#include <deckcast/analysis/loop_points.hpp>
#include <deckcast/analysis/structure.hpp>
#include <deckcast/analysis/vocals.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr double rate = 44100.0;

/// Makes the waveform data of a dance track of 5 minutes at 128 BPM (100 bins each second): a kick
/// on each beat, with a breakdown without the kick from bar 64 to bar 80.
dc::analysis::Waveform make_waveform() {
    dc::analysis::Waveform w;
    w.sample_rate = rate;
    w.frames_per_bin = rate / 100.0;
    const std::size_t bins = 30000;
    w.frames = static_cast<std::uint64_t>(bins * 441);
    w.bins.resize(bins);
    const double beat_s = 60.0 / 128.0;
    for (std::size_t i = 0; i < bins; ++i) {
        const double t = static_cast<double>(i) / 100.0;
        const double beat = t / beat_s;
        const bool breakdown = beat >= 256.0 && beat < 320.0;
        const double phase = beat - std::floor(beat);
        const auto kick = static_cast<float>(breakdown ? 0.0 : std::exp(-phase * 8.0));
        const auto hum = static_cast<float>(0.2 + 0.05 * std::sin(t));
        w.bins[i] = {-0.5F - 0.4F * kick, 0.5F + 0.4F * kick, hum + 0.3F * kick, 0.9F * kick, hum, 0.3F * hum};
    }
    return w;
}

/// Makes a vocal activity of 5 minutes with vocals in every second 16 seconds.
dc::analysis::VocalActivity make_vocals() {
    dc::analysis::VocalActivity v;
    v.values_per_second = rate / 960.0;
    v.values.resize(static_cast<std::size_t>(300.0 * v.values_per_second));
    for (std::size_t i = 0; i < v.values.size(); ++i) {
        v.values[i] =
            (static_cast<std::size_t>(static_cast<double>(i) / v.values_per_second) / 16) % 2 == 1 ? 0.8F : 0.0F;
    }
    return v;
}

/// Finds the downbeat and the sections of a track of 5 minutes.
void BM_AnalyzeStructure(benchmark::State& state) {
    const auto w = make_waveform();
    const dc::analysis::BeatGrid grid{128.0, 0.0};
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::analysis::analyze_structure(w, grid));
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(w.bins.size()));
}
BENCHMARK(BM_AnalyzeStructure)->Unit(benchmark::kMicrosecond);

/// Suggests the cue points of a track of 5 minutes, from its structure and vocal activity.
void BM_SuggestCues(benchmark::State& state) {
    const auto w = make_waveform();
    const auto structure = dc::analysis::analyze_structure(w, dc::analysis::BeatGrid{128.0, 0.0});
    const auto vocals = make_vocals();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::analysis::suggest_cues(w, &*structure, &vocals));
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(w.bins.size()));
}
BENCHMARK(BM_SuggestCues)->Unit(benchmark::kMicrosecond);

/// Suggests loops of a target length in bars (the argument) in a track of 5 minutes.
void BM_SuggestLoops(benchmark::State& state) {
    const auto w = make_waveform();
    const auto structure = dc::analysis::analyze_structure(w, dc::analysis::BeatGrid{128.0, 0.0});
    const auto vocals = make_vocals();
    dc::analysis::LoopOptions options;
    options.target_bars = static_cast<int>(state.range(0));
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::analysis::suggest_loops(*structure, &vocals, options));
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(structure->beats.size()));
}
BENCHMARK(BM_SuggestLoops)->Arg(4)->Arg(16)->Unit(benchmark::kMicrosecond);

/// Finds the vocal activity of 10 s of stereo audio with a sung melody over a chord.
void BM_VocalAnalyzer(benchmark::State& state) {
    const auto frames = static_cast<std::size_t>(10.0 * rate);
    std::vector<float> audio(frames * 2);
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / rate;
        const double f0 = 262.0 * std::exp2(40.0 * std::sin(2.0 * std::numbers::pi * 5.5 * t) / 1200.0);
        double v = 0.1 * std::sin(2.0 * std::numbers::pi * 220.0 * t);
        for (int h = 1; h <= 6; ++h) {
            v += 0.1 / h * std::sin(2.0 * std::numbers::pi * f0 * h * t);
        }
        audio[2 * f] = audio[2 * f + 1] = static_cast<float>(v);
    }
    for (auto _ : state) {
        dc::analysis::VocalAnalyzer analyzer(rate, 2);
        for (std::size_t at = 0; at < audio.size(); at += 8192) {
            analyzer.add(std::span<const float>(audio).subspan(at, std::min<std::size_t>(8192, audio.size() - at)));
        }
        benchmark::DoNotOptimize(analyzer.finish());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(frames));
}
BENCHMARK(BM_VocalAnalyzer)->Unit(benchmark::kMillisecond);

/// Runs the phase lock once for each block of 256 frames, as the audio thread does.
void BM_PhaseLockUpdate(benchmark::State& state) {
    dc::analysis::PhaseLock lock;
    lock.set_match(*dc::analysis::match_tempo(128.0, 126.0));
    const double block_s = 256.0 / 48000.0;
    double leader = 0.0;
    double follower = 0.1;
    for (auto _ : state) {
        double r = lock.update(leader, follower, 60.0 / 128.0, block_s);
        leader += block_s * 128.0 / 60.0;
        follower += block_s * 126.0 / 60.0 * r;
        benchmark::DoNotOptimize(r);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PhaseLockUpdate);

}  // namespace
