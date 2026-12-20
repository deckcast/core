// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/project_file.hpp>

#include <benchmark/benchmark.h>

#include <string>

namespace dvd = dc::dvd;

namespace {

/// Makes a large project: 99 titles with 99 chapters, and 20 menus of 36 buttons.
dvd::Project large_project() {
    auto p = dvd::new_project("Bench", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    for (int t = 0; t < 99; ++t) {
        const auto id = dvd::add_video_title(p, "Title " + std::to_string(t), "clip.mp4");
        for (int c = 1; c < 99; ++c) {
            dvd::add_chapter(p, id, c * 2 * dvd::kTicksPerSecond);
        }
    }
    for (int m = 0; m < 20; ++m) {
        dvd::Menu menu;
        menu.id = p.new_id();
        menu.name = "Menu " + std::to_string(m);
        for (int b = 0; b < 36; ++b) {
            const double x = 0.1 + 0.13 * (b % 6);
            const double y = 0.1 + 0.13 * (b / 6);
            menu.pages[0].items.push_back(
                {p.new_id(),
                 {x, y, x + 0.1, y + 0.1},
                 dvd::ButtonItem{
                     "B", {}, {}, {dvd::LinkKind::title, p.titles[static_cast<dc::usize>(b)].id, 0, 0}, {}}});
        }
        p.menus.push_back(menu);
    }
    return p;
}

/// Measures the rules check of a large project (the editor runs it after each change).
void BM_CheckProject(benchmark::State& state) {
    const auto p = large_project();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dvd::check_project(p));
    }
}
BENCHMARK(BM_CheckProject);

/// Measures the JSON write and read of a large project (each save and open).
void BM_ProjectJsonRoundTrip(benchmark::State& state) {
    const auto p = large_project();
    for (auto _ : state) {
        auto back = dvd::project_from_json(dvd::project_to_json(p));
        benchmark::DoNotOptimize(back);
    }
}
BENCHMARK(BM_ProjectJsonRoundTrip);

}  // namespace
