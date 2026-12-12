// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/ring_buffer.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <vector>

using dc::f32;
using dc::s64;
using dc::usize;

namespace {

/// Measures the write and read of blocks of samples through a RingBuffer on one thread.
void BM_RingBufferWriteRead(benchmark::State& state) {
    const auto block = static_cast<usize>(state.range(0));
    dc::RingBuffer<f32> ring(block * 4);
    std::vector<f32> in(block, 0.5F);
    std::vector<f32> out(block);
    for (auto _ : state) {
        benchmark::DoNotOptimize(ring.write(in));
        benchmark::DoNotOptimize(ring.read(out));
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(block));
}
BENCHMARK(BM_RingBufferWriteRead)->Arg(64)->Arg(256)->Arg(1024);

}  // namespace
