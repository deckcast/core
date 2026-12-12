// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fx/effects.hpp>
#include <deckcast/fx/unit.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

/// The settings of the benchmarks: 48 kHz stereo.
const dc::fx::ProcessSpec spec{48000.0, 1024, 2};

/// Makes interleaved stereo audio of the given frame count.
std::vector<f32> make_audio(usize frames) {
    std::vector<f32> audio(frames * 2);
    for (usize i = 0; i < audio.size(); ++i) {
        audio[i] = 0.5F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.731));
    }
    return audio;
}

/// Measures one effect kind on stereo blocks of 256 frames.
void BM_Effect(benchmark::State& state) {
    const auto kind = static_cast<dc::fx::EffectKind>(state.range(0));
    auto effect = dc::fx::make_effect(kind);
    static_cast<void>(effect->prepare(spec));
    if (kind == dc::fx::EffectKind::filter) {
        effect->set_param(dc::fx::Filter::position, -0.5F);
    }
    if (kind == dc::fx::EffectKind::beat_roll) {
        effect->set_param(dc::fx::BeatRoll::active, 1.0F);
    }
    const auto input = make_audio(256);
    auto audio = input;
    for (auto _ : state) {
        std::copy(input.begin(), input.end(), audio.begin());  // Fresh input: no decay to denormals.
        effect->process(audio, 2);
        benchmark::ClobberMemory();
    }
    state.SetLabel(std::string(dc::fx::to_string(kind)));
    state.SetItemsProcessed(state.iterations() * 256);
}
BENCHMARK(BM_Effect)->DenseRange(0, static_cast<int>(dc::fx::EffectKind::beat_roll));

/// Measures a full unit (filter, echo, reverb, flanger, all on) on stereo blocks of 256 frames.
void BM_FullUnit(benchmark::State& state) {
    dc::fx::FxUnit unit;
    static_cast<void>(unit.add(std::make_unique<dc::fx::Filter>()));
    static_cast<void>(unit.add(std::make_unique<dc::fx::Echo>()));
    static_cast<void>(unit.add(std::make_unique<dc::fx::Reverb>()));
    static_cast<void>(unit.add(std::make_unique<dc::fx::Flanger>()));
    static_cast<void>(unit.prepare(spec));
    for (usize i = 0; i < unit.size(); ++i) {
        unit.set_enabled(i, true);
    }
    unit.reset();
    const auto input = make_audio(256);
    auto audio = input;
    for (auto _ : state) {
        std::copy(input.begin(), input.end(), audio.begin());
        unit.process(audio, 2);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * 256);
}
BENCHMARK(BM_FullUnit);

}  // namespace
