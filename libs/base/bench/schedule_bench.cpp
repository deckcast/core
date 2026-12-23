// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/civil.hpp>
#include <deckcast/base/cron.hpp>
#include <deckcast/base/repeat_rule.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

namespace {

using dc::s64;
using dc::TimeZone;

/// Gives a zone that changes its clocks, or UTC when the build has no database.
TimeZone london() {
    auto zone = TimeZone::find("Europe/London");
    return zone.ok() ? zone.value() : TimeZone::utc();
}

/// Measures the change from local time to UTC, two times for each show of a schedule.
void BM_LocalToUtc(benchmark::State& state) {
    const TimeZone zone = london();
    s64 local = 1'806'000'000;
    for (auto _ : state) {
        benchmark::DoNotOptimize(zone.to_utc_s(local));
        local += 3600;
    }
}
BENCHMARK(BM_LocalToUtc);

/// Finds the next run of a daily cron expression.
void BM_NextRun(benchmark::State& state) {
    const auto schedule = dc::parse_cron("30 2 * * *").value();
    const auto zone = TimeZone::utc();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::next_run_ms(schedule, zone, 1'796'891'405'000));
    }
}
BENCHMARK(BM_NextRun);

/// Reads the text of a rule.
void BM_ParseRepeatRule(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::parse_repeat_rule("FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR;UNTIL=20301231T235959Z"));
    }
}
BENCHMARK(BM_ParseRepeatRule);

/// Gives the events of one year of a rule. The series started 10 years before, when old is 1.
void repeat_year(benchmark::State& state, const char* text) {
    const auto rule = dc::parse_repeat_rule(text).value();
    const TimeZone zone = TimeZone::utc();
    const s64 from = dc::civil::day_of_civil(2027, 1, 1) * 86'400;
    const s64 first = dc::civil::day_of_civil(state.range(0) != 0 ? 2017 : 2027, 1, 1) * 86'400;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::repeat_times(rule, first, zone, from, from + s64{365} * 86'400));
    }
}
BENCHMARK_CAPTURE(repeat_year, daily, "FREQ=DAILY")->ArgName("old")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(repeat_year, workdays, "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR")->ArgName("old")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(repeat_year, last_sunday, "FREQ=MONTHLY;BYDAY=-1SU")->ArgName("old")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(repeat_year, counted, "FREQ=DAILY;COUNT=5000")->ArgName("old")->Arg(0)->Arg(1);

}  // namespace
