// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timeline_disc.hpp>
#include <deckcast/mastering/timeline_project.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

using dc::f32;
using dc::f64;
using dc::u64;
using dc::u8;
using dc::usize;

namespace {

using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the benchmark uses many names.

/// Makes a timeline of 20 tracks of 30 s from one media file, with fades, and its audio.
std::pair<Timeline, MediaAudio> album() {
    auto audio = std::make_shared<dc::formats::PcmAudio>();
    audio->sample_rate = 44100;
    audio->channels = 2;
    audio->samples.resize(44100 * 30 * 2);
    for (usize i = 0; i < audio->samples.size(); ++i) {
        audio->samples[i] = 0.3F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.01));
    }
    Timeline t;
    Media m;
    m.name = "tone";
    m.samples = 44100 * 30;
    const u64 id = t.add_media(m).value();
    for (int k = 0; k < 20; ++k) {
        const u64 e = t.append_media(id).value();
        (void)t.set_fades(e, Fade{FadeShape::smooth, 75}, Fade{FadeShape::slow, 150});
    }
    return {std::move(t), MediaAudio{{id, audio}}};
}

/// Measures the 16-bit disc stream with dither: 10 s of audio, as write_disc() and write_ddp() read it.
void BM_DiscSource(benchmark::State& state) {
    auto [t, audio] = album();
    const auto disc = make_disc(t.state()).value();
    const auto plan = RenderPlan::make(t.state(), audio).value();
    std::vector<u8> bytes(750 * 2352);
    for (auto _ : state) {
        auto out = make_disc_output(plan, disc).value();
        auto r = out.source(bytes);
        benchmark::DoNotOptimize(r.ok());
    }
    state.SetItemsProcessed(state.iterations() * 750 * 588);
}
BENCHMARK(BM_DiscSource)->Unit(benchmark::kMillisecond);

/// Measures the save and the load of the project file of the album.
void BM_ProjectJson(benchmark::State& state) {
    auto [t, audio] = album();
    for (auto _ : state) {
        const auto text = timeline_to_json(t.state());
        auto back = timeline_from_json(text);
        benchmark::DoNotOptimize(back.ok());
    }
}
BENCHMARK(BM_ProjectJson)->Unit(benchmark::kMicrosecond);

}  // namespace
