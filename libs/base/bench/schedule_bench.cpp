// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/schedule.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

using dc::s64;

namespace {

/// Finds the next run of a daily schedule.
void BM_NextRun(benchmark::State& state) {
    const auto schedule = dc::parse_cron("30 2 * * *").value();
    const auto zone = dc::TimeZone::utc();
    s64 after = 1796891405000;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::next_run_ms(schedule, zone, after));
    }
}
BENCHMARK(BM_NextRun);

}  // namespace
