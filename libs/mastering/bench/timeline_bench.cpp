// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timeline.hpp>

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

using dc::s64;
using dc::u64;

namespace {

/// Makes a full disc: 99 tracks of 45 s, each with a volume envelope and an index marker.
dc::mastering::Timeline full_disc(std::vector<u64>& events) {
    dc::mastering::Timeline t;
    for (int i = 0; i < 99; ++i) {
        dc::mastering::Media m;
        m.path = "/music/" + std::to_string(i) + ".flac";
        m.name = "Track " + std::to_string(i + 1);
        m.samples = 45 * 44100;
        const auto id = t.add_media(m);
        const auto e = t.append_media(id.value());
        events.push_back(e.value());
        (void)t.set_volume_envelope(e.value(), {{0, -3.0}, {1000, 0.0}, {3000, -6.0}});
        (void)t.add_index(t.find_event(e.value())->start + 1500);
    }
    return t;
}

/// Measures one ripple move of an event in a full disc: the copy, the check and the undo step of an edit.
void BM_TimelineRippleMove(benchmark::State& state) {
    std::vector<u64> events;
    auto t = full_disc(events);
    s64 delta = 1;
    for (auto _ : state) {
        const auto* e = t.find_event(events[10]);
        auto r = t.move_event(events[10], e->start + delta, 0, true);
        benchmark::DoNotOptimize(r.ok());
        delta = -delta;
    }
}
BENCHMARK(BM_TimelineRippleMove)->Unit(benchmark::kMicrosecond);

/// Measures snapping on a full disc, as a drag does for each mouse move.
void BM_TimelineSnap(benchmark::State& state) {
    std::vector<u64> events;
    const auto t = full_disc(events);
    s64 p = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(t.snap(p, 20));
        p = (p + 7919) % t.end();
    }
}
BENCHMARK(BM_TimelineSnap);

}  // namespace
