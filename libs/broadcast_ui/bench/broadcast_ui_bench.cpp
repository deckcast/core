// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the station pages: the work that the window does each second, after each change and for each picture.

#include "../tests/sample_station.hpp"
#include "database_file.hpp"

#include <benchmark/benchmark.h>

#include <deckcast/app/application.hpp>
#include <deckcast/broadcast_ui/clockwheel_page.hpp>
#include <deckcast/broadcast_ui/day_log_page.hpp>
#include <deckcast/broadcast_ui/rundown_page.hpp>
#include <deckcast/broadcast_ui/schedule_page.hpp>
#include <deckcast/broadcast_ui/station_fields.hpp>

#include <memory>
#include <stdexcept>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;

/// Makes a page on the sample station, on Friday at 14:20, with the rundown and the log of the day.
template <class PageType>
std::unique_ptr<PageWindow<PageType>> make_page(const dc::db::test::DatabaseFile& file) {
    auto window = std::make_unique<PageWindow<PageType>>(file.config(), 0,
                                                         dc::ui::Theme::make(dc::ui::Product::air, dc::ui::Mode::dark));
    // A page without its rundown gives wrong numbers.
    const auto failed = [](const dc::Error& error) { throw std::runtime_error(error.message); };
    window->page_link->edit(
        [](Station& station, StationSelection&) -> dc::Result<void> {
            (void)add_channel(*station.plans, dc::broadcast::ChannelKind::radio);
            return {};
        },
        failed);
    window->tick();
    window->page_link->make_rundown(failed);
    window->settle();
    window->now += 14 * hour + 20 * minute;
    window->page_link->edit(
        [now = window->now](Station& station, StationSelection& selection) -> dc::Result<void> {
            const auto items = station.log->rundown(selection.channel, friday, friday + 24 * hour).value();
            return station.log->append(selection.channel, play(items, now));
        },
        failed);
    window->tick();
    return window;
}

/// Measures one tick with a poll of the database that finds no change, with the worker thread.
void BM_Tick(benchmark::State& state) {
    const dc::db::test::DatabaseFile file("broadcast_ui_bench");
    const auto window = make_page<RundownPage>(file);
    for (auto _ : state) {
        window->page.tick();
        window->queue.settle(*window->page_link);
    }
}
BENCHMARK(BM_Tick)->UseRealTime();

/// Measures the read of the day and the fill of the page, as after each change in the database.
template <class PageType>
void BM_ShowDay(benchmark::State& state) {
    const dc::db::test::DatabaseFile file("broadcast_ui_bench");
    const auto window = make_page<PageType>(file);
    for (auto _ : state) {
        window->page_link->edit([](Station&, StationSelection&) -> dc::Result<void> { return {}; }, {});
        window->queue.settle(*window->page_link);
    }
    state.counters["items"] = static_cast<double>(window->page.view().rundown.size());
}
BENCHMARK(BM_ShowDay<RundownPage>)->UseRealTime()->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_ShowDay<SchedulePage>)->UseRealTime()->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_ShowDay<DayLogPage>)->UseRealTime()->Unit(benchmark::kMicrosecond);
BENCHMARK(BM_ShowDay<ClockwheelPage>)->UseRealTime()->Unit(benchmark::kMicrosecond);

/// Measures the layout and the picture of a page with the CPU renderer.
template <class PageType>
void BM_DrawPage(benchmark::State& state) {
    const dc::db::test::DatabaseFile file("broadcast_ui_bench");
    const auto window = make_page<PageType>(file);
    for (auto _ : state) {
        auto picture = dc::app::draw_root(window->root, {1280, 760}, 1.0F);
        benchmark::DoNotOptimize(picture);
    }
}
BENCHMARK(BM_DrawPage<RundownPage>)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_DrawPage<SchedulePage>)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_DrawPage<DayLogPage>)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_DrawPage<ClockwheelPage>)->Unit(benchmark::kMillisecond);

/// Measures a search that finds nothing, which reads the full library. It runs after each key.
void BM_FindItems(benchmark::State& state) {
    const Library library = sample_library(static_cast<int>(state.range(0)));
    for (auto _ : state) {
        benchmark::DoNotOptimize(find_items(*library, "open xyz", max_found));
    }
}
BENCHMARK(BM_FindItems)->Arg(1000)->Arg(100'000)->Unit(benchmark::kMicrosecond);

}  // namespace
