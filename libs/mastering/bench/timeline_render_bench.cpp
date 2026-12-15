// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timeline_render.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <memory>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s64;
using dc::u64;
using dc::usize;

namespace {

using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the benchmark uses many names.

/// Makes a plan with two 20-second events that crossfade over 5 s, each with fades, a volume envelope and a
/// pan envelope. effects: also add an "eq3" and an echo to each event.
std::shared_ptr<const RenderPlan> busy_plan(bool effects) {
    auto audio = std::make_shared<dc::formats::PcmAudio>();
    audio->sample_rate = 44100;
    audio->channels = 2;
    audio->samples.resize(44100 * 20 * 2);
    for (usize i = 0; i < audio->samples.size(); ++i) {
        audio->samples[i] = 0.3F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.01));
    }
    Timeline t;
    Media m;
    m.name = "tone";
    m.samples = 44100 * 20;
    const u64 id = t.add_media(m).value();
    for (int k = 0; k < 2; ++k) {
        Event e;
        e.media = id;
        e.layer = k;
        e.start = k * 1125;
        e.length = 1500;
        e.fade_in = Fade{FadeShape::smooth, 75};
        e.fade_out = Fade{FadeShape::fast, 75};
        e.volume = {{0, -3.0}, {750, 0.0}, {1500, -6.0}};
        e.pan = {{0, -0.5}, {1500, 0.5}};
        if (effects) {
            e.effects = {EventEffect{"eq3", {{"low", 3.0F}, {"high", -2.0F}}, false}, EventEffect{"echo", {}, false}};
        }
        (void)t.insert_event(e, false);
    }
    return RenderPlan::make(t.state(), MediaAudio{{id, audio}}).value();
}

/// Measures the render of 1 s of the crossfade, with fades and envelopes on both events. Real time is 1 s.
void BM_RenderTimeline(benchmark::State& state) {
    const auto plan = busy_plan(state.range(0) != 0);
    auto renderer = Renderer::make(plan).value();
    std::vector<f32> out(44100 * 2);
    for (auto _ : state) {
        renderer->seek(44100 * 15);
        renderer->render(out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * 44100);
}
BENCHMARK(BM_RenderTimeline)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Measures the shuttle at 1.37 times for one audio callback of 512 frames.
void BM_PlayerVarispeed(benchmark::State& state) {
    auto player = TimelinePlayer::make(busy_plan(false)).value();
    player->set_rate(1.37);
    std::vector<f32> out(512 * 2);
    for (auto _ : state) {
        if (player->position() > 44100.0 * 30) {
            player->seek(0.0);
        }
        player->process(out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * 512);
}
BENCHMARK(BM_PlayerVarispeed);

/// Measures the clip check of the 35-second plan.
void BM_CheckClips(benchmark::State& state) {
    const auto plan = busy_plan(false);
    for (auto _ : state) {
        auto r = check_clips(plan);
        benchmark::DoNotOptimize(r.ok());
    }
    state.SetItemsProcessed(state.iterations() * plan->end());
}
BENCHMARK(BM_CheckClips)->Unit(benchmark::kMillisecond);

}  // namespace
