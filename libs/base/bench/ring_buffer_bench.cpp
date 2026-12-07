// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/ring_buffer.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <vector>

namespace {

/// Measures the write and read of blocks of samples through a RingBuffer on one thread.
void BM_RingBufferWriteRead(benchmark::State& state) {
    const auto block = static_cast<std::size_t>(state.range(0));
    dc::RingBuffer<float> ring(block * 4);
    std::vector<float> in(block, 0.5F);
    std::vector<float> out(block);
    for (auto _ : state) {
        benchmark::DoNotOptimize(ring.write(in));
        benchmark::DoNotOptimize(ring.read(out));
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(block));
}
BENCHMARK(BM_RingBufferWriteRead)->Arg(64)->Arg(256)->Arg(1024);

}  // namespace
