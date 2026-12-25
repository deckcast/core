// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the page of the night: the work that the window does each second and for each picture.

#include "../tests/sample_night.hpp"

#include <benchmark/benchmark.h>

#include <deckcast/app/application.hpp>

namespace {

using namespace dc::venue_ui;

/// Makes a page with a night in a database in memory.
std::unique_ptr<test::PageWindow> make_page() {
    auto window = std::make_unique<test::PageWindow>("vox", dc::db::Config{}, 162,
                                                     dc::ui::Theme::make(dc::ui::Product::vox, dc::ui::Mode::dark));
    window->page.link().edit([](dc::venue::NightStore& store, dc::venue::NightId) -> dc::Result<dc::venue::NightId> {
        return test::add_sample(store);
    });
    window->settle();
    return window;
}

/// Measures the texts that each tick makes. The database is not in the time.
void BM_HandoverStatus(benchmark::State& state) {
    const auto window = make_page();
    const dc::venue::NightPlan& plan = window->page.view().plan;
    const VenueClock clock;
    for (auto _ : state) {
        benchmark::DoNotOptimize(status_text(plan, window->now, clock));
        benchmark::DoNotOptimize(handover_status(plan, window->now, "vox"));
    }
}
BENCHMARK(BM_HandoverStatus);

/// Measures one tick with a poll of the database that finds no change, with the worker thread.
void BM_Tick(benchmark::State& state) {
    const auto window = make_page();
    for (auto _ : state) {
        window->page.tick();
        window->queue.settle(window->page.link());
    }
}
BENCHMARK(BM_Tick)->UseRealTime();

/// Measures the layout and the picture of the page with the CPU renderer.
void BM_DrawPage(benchmark::State& state) {
    const auto window = make_page();
    for (auto _ : state) {
        auto picture = dc::app::draw_root(window->root, {1100, 620}, 1.0F);
        benchmark::DoNotOptimize(picture);
    }
}
BENCHMARK(BM_DrawPage)->Unit(benchmark::kMillisecond);

}  // namespace
