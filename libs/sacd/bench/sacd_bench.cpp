// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/sacd/check.hpp>
#include <deckcast/sacd/project_file.hpp>

#include <benchmark/benchmark.h>

#include <string>

namespace sacd = dc::sacd;

namespace {

/// Makes a large project: a disc with a stereo and a 6-channel area of 255 tracks each, with titles, ISRCs and 20
/// index points in each track.
sacd::Project large_project() {
    auto p = sacd::new_project("Bench");
    p.discs[0].image_name = "BENCH";
    sacd::Area multi;
    multi.kind = sacd::AreaKind::six;
    p.discs[0].multichannel = multi;
    for (auto* area : {&*p.discs[0].stereo, &*p.discs[0].multichannel}) {
        for (int t = 0; t < 255; ++t) {
            sacd::add_clip(p, *area, "track.dsf", 0, 2'250);
            auto& track = area->tracks.back();
            sacd::set_text(track.texts, 0, sacd::TextType::title, "Track " + std::to_string(t));
            track.isrc = "USABC2600001";
            for (dc::u64 i = 1; i <= 20; ++i) {
                track.indexes.push_back(track.start + i * 100);
            }
        }
    }
    return p;
}

/// Checks a large project (without a probe of files).
void BM_CheckProject(benchmark::State& state) {
    const auto p = large_project();
    sacd::CheckOptions options;
    options.files = false;
    for (auto _ : state) {
        benchmark::DoNotOptimize(sacd::check_project(p, options));
    }
}
BENCHMARK(BM_CheckProject);

/// Writes a large project to JSON and reads it back.
void BM_ProjectJson(benchmark::State& state) {
    const auto p = large_project();
    for (auto _ : state) {
        benchmark::DoNotOptimize(sacd::project_from_json(sacd::project_to_json(p)));
    }
}
BENCHMARK(BM_ProjectJson);

}  // namespace
