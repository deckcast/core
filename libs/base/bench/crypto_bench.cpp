// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <span>
#include <vector>

namespace {

/// Gives 16 MiB of bytes with a pattern, the data of a checksum of an image file.
std::vector<dc::u8> make_bytes() {
    std::vector<dc::u8> bytes(std::size_t{16} << 20);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<dc::u8>((i * 2654435761U) >> 24U);
    }
    return bytes;
}

/// Calculates the SHA-1 digest of 16 MiB in parts of 1 MiB.
void BM_Sha1(benchmark::State& state) {
    const auto bytes = make_bytes();
    for (auto _ : state) {
        dc::Sha1 digest;
        for (std::size_t at = 0; at < bytes.size(); at += std::size_t{1} << 20) {
            digest.update(std::span<const dc::u8>(bytes).subspan(at, std::size_t{1} << 20));
        }
        benchmark::DoNotOptimize(digest.finish());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
}
BENCHMARK(BM_Sha1)->Unit(benchmark::kMillisecond);

/// Calculates the SHA-256 digest of 16 MiB in parts of 1 MiB.
void BM_Sha256(benchmark::State& state) {
    const auto bytes = make_bytes();
    for (auto _ : state) {
        dc::Sha256 digest;
        for (std::size_t at = 0; at < bytes.size(); at += std::size_t{1} << 20) {
            digest.update(std::span<const dc::u8>(bytes).subspan(at, std::size_t{1} << 20));
        }
        benchmark::DoNotOptimize(digest.finish());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
}
BENCHMARK(BM_Sha256)->Unit(benchmark::kMillisecond);

}  // namespace
