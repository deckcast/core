// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmark of the QR codes. A window makes a code one time for each address.

#include <deckcast/base/qr_code.hpp>

#include <benchmark/benchmark.h>

#include <string>

namespace {

/// Measures the code of a text with a number of bytes.
void BM_QrCode(benchmark::State& state) {
    const std::string text(static_cast<dc::usize>(state.range(0)), 'a');
    for (auto _ : state) {
        auto code = dc::QrCode::make(text);
        benchmark::DoNotOptimize(code);
    }
}
BENCHMARK(BM_QrCode)->Arg(32)->Arg(213)->Unit(benchmark::kMicrosecond);

}  // namespace
