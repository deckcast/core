// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/local_plan_store.hpp>

#include <benchmark/benchmark.h>

#include <memory>
#include <string>
#include <utility>

namespace {

using dc::s64;
using namespace dc::broadcast;

constexpr s64 day_s = 86'400;
constexpr s64 week_ms = 7 * day_s * 1000;
constexpr s64 start_s = 1'804'982'400;  // 2027-03-14 00:00, two weeks before the clocks change in Europe.

/// Fills a store with a channel that has a different show in each hour of the week, and changes of the first events of
/// each show. A usual station has 20 to 170 show times.
ChannelId fill(PlanStore& store, s64 show_times, s64 changes_each) {
    const char* zone = dc::has_time_zone_database() ? "Europe/London" : "UTC";
    const ChannelId channel = store.save(Channel{0, ChannelKind::radio, "FM", zone}).value();
    for (s64 i = 0; i < show_times; ++i) {
        const ShowId show = store.save(Show{0, channel, "Show " + std::to_string(i), "Host", "", 0}).value();
        const s64 first = start_s + i % 168 * 3600;
        const ShowTimeId time = store.save(ShowTime{0, show, first, 3600, "FREQ=WEEKLY", 0}).value();
        for (s64 c = 0; c < changes_each; ++c) {
            (void)store.save(ShowChange{0, time, first + c * 7 * day_s, ShowChangeKind::cancelled, 0, 0, "", ""});
        }
    }
    return channel;
}

/// Makes a store in memory with the rows of the arguments.
std::pair<std::unique_ptr<LocalPlanStore>, ChannelId> make_store(benchmark::State& state) {
    auto store = std::move(LocalPlanStore::open(dc::db::Config{}, "bench")).value();
    auto transaction = dc::db::Transaction::begin(store->connection());
    const ChannelId channel = fill(*store, state.range(0), state.range(1));
    (void)transaction.value().commit();
    return {std::move(store), channel};
}

/// Measures the read of a plan from the database, after each change.
void BM_ReadPlan(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    for (auto _ : state) {
        auto plan = store->plan(channel);
        benchmark::DoNotOptimize(plan);
    }
}
BENCHMARK(BM_ReadPlan)->Args({24, 0})->Args({168, 10});

/// Measures the events of the week of a calendar, one year after the start of the series.
void BM_WeekInstances(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    const ChannelPlan plan = store->plan(channel).value();
    const s64 from = start_s * 1000 + 54 * week_ms;
    for (auto _ : state) {
        auto week = plan.instances(from, from + week_ms);
        benchmark::DoNotOptimize(week);
    }
}
BENCHMARK(BM_WeekInstances)->Args({24, 0})->Args({168, 0})->Args({168, 10});

/// Measures the gaps, the overlaps and the show on air of one week, which a screen finds again for each picture.
void BM_WeekRules(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    const s64 from = start_s * 1000 + 54 * week_ms;
    const auto week = store->instances(channel, from, from + week_ms).value();
    for (auto _ : state) {
        benchmark::DoNotOptimize(find_problems(week, from, from + week_ms));
        benchmark::DoNotOptimize(on_air(week, from + week_ms - 1));
    }
}
BENCHMARK(BM_WeekRules)->Args({168, 0});

/// Measures the save of a show time that is already there.
void BM_SaveShowTime(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    PlanStore& plans = *store;
    ShowTime time = plans.plan(channel).value().times.front();
    for (auto _ : state) {
        time.length_s = time.length_s == 3600 ? 1800 : 3600;
        benchmark::DoNotOptimize(plans.save(time));
    }
}
BENCHMARK(BM_SaveShowTime)->Args({168, 0});

}  // namespace
