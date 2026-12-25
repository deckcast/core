// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/report.hpp>

#include <benchmark/benchmark.h>

#include <string>

namespace {

/// Measures the file of a report of one month of a station: 15,000 rows with 8 columns.
template <class Writer>
void BM_WriteReport(benchmark::State& state) {
    dc::Report report;
    report.title = "As-run report";
    for (int c = 0; c < 8; ++c) {
        report.columns.push_back({"Column " + std::to_string(c)});
    }
    for (int r = 0; r < 15'000; ++r) {
        report.rows.emplace_back(8, "Café number " + std::to_string(r));
    }
    const Writer writer;
    for (auto _ : state) {
        benchmark::DoNotOptimize(writer.write(report));
    }
}
BENCHMARK(BM_WriteReport<dc::CsvReportWriter>)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_WriteReport<dc::PdfReportWriter>)->Unit(benchmark::kMillisecond);

}  // namespace
