// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/job.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <atomic>
#include <functional>
#include <string_view>

/// Measures the cost of one block of a task: the cancel check and the progress report through JobControl.
void BM_JobControlBlock(benchmark::State& state) {
    dc::f64 last = 0.0;
    const std::atomic<bool> cancel{false};
    const dc::JobControl control([&last](std::string_view, dc::f64 fraction) { last = fraction; }, &cancel);
    const auto part = control.part(0.0, 0.8, "Writing");
    dc::u64 done = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(part.check().ok());
        part.report(++done, dc::u64{1} << 40);
        benchmark::DoNotOptimize(last);
    }
    state.SetItemsProcessed(static_cast<dc::s64>(state.iterations()));
}
BENCHMARK(BM_JobControlBlock);

/// Measures the same block with a plain function and a cancel flag, as a base for the comparison.
void BM_PlainCallbackBlock(benchmark::State& state) {
    dc::f64 last = 0.0;
    const std::atomic<bool> cancel{false};
    const std::function<void(dc::f64)> progress = [&last](dc::f64 fraction) { last = fraction; };
    dc::u64 done = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::is_cancelled(&cancel));
        progress(static_cast<dc::f64>(++done) / static_cast<dc::f64>(dc::u64{1} << 40));
        benchmark::DoNotOptimize(last);
    }
    state.SetItemsProcessed(static_cast<dc::s64>(state.iterations()));
}
BENCHMARK(BM_PlainCallbackBlock);
