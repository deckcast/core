// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the page of the screens: the work of each second, and the picture of the page.

#include "../tests/screens_window.hpp"

#include <deckcast/app/application.hpp>

#include <benchmark/benchmark.h>

#include "database_file.hpp"

#include <memory>

namespace {

using namespace dc::venue_ui;

/// Gives the theme of the page.
dc::ui::Theme vox_dark() {
    return dc::ui::Theme::make(dc::ui::Product::vox, dc::ui::Mode::dark);
}

/// A page with 8 screens that show the test song.
struct BusyPage {
    /// Pairs the screens.
    BusyPage() {
        window.pair({"Screen 1", "Screen 2", "Screen 3", "Screen 4", "Screen 5", "Screen 6", "Screen 7", "Screen 8"});
        window.room.screens->start_test(window.now);
        window.tick();
    }

    dc::db::test::DatabaseFile file{"screens_page_bench"};
    test::ScreensWindow window{file.config(), test::vox_shows(), vox_dark()};
};

/// Measures one tick with no change, with the worker thread.
void BM_ScreensTick(benchmark::State& state) {
    BusyPage busy;
    for (auto _ : state) {
        busy.window.page.tick();
        busy.window.queue.settle(busy.window.page.link());
    }
}
BENCHMARK(BM_ScreensTick)->UseRealTime()->Unit(benchmark::kMicrosecond);

/// Measures the layout and the picture of the page with the CPU renderer.
void BM_DrawScreensPage(benchmark::State& state) {
    BusyPage busy;
    for (auto _ : state) {
        auto picture = dc::app::draw_root(busy.window.root, {1100, 760}, 1.0F);
        benchmark::DoNotOptimize(picture);
    }
}
BENCHMARK(BM_DrawScreensPage)->Unit(benchmark::kMillisecond);

}  // namespace
