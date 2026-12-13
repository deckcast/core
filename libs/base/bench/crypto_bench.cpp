// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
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

/// Calculates a checksum or digest of 16 MiB in parts of 1 MiB with a class that has update() and finish() or
/// value().
template <typename H>
void hash_16mib(benchmark::State& state) {
    const auto bytes = make_bytes();
    for (auto _ : state) {
        H h;
        for (std::size_t at = 0; at < bytes.size(); at += std::size_t{1} << 20) {
            h.update(std::span<const dc::u8>(bytes).subspan(at, std::size_t{1} << 20));
        }
        if constexpr (requires { h.finish(); }) {
            benchmark::DoNotOptimize(h.finish());
        } else {
            benchmark::DoNotOptimize(h.value());
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
}

/// Calculates the CRC-16/ARC of 16 MiB.
void BM_Crc16(benchmark::State& state) {
    hash_16mib<dc::Crc16>(state);
}
BENCHMARK(BM_Crc16)->Unit(benchmark::kMillisecond);

/// Calculates the CRC-64/XZ of 16 MiB.
void BM_Crc64(benchmark::State& state) {
    hash_16mib<dc::Crc64>(state);
}
BENCHMARK(BM_Crc64)->Unit(benchmark::kMillisecond);

/// Calculates the SHA-512 digest of 16 MiB.
void BM_Sha512(benchmark::State& state) {
    hash_16mib<dc::Sha512>(state);
}
BENCHMARK(BM_Sha512)->Unit(benchmark::kMillisecond);

/// Calculates the SHA3-256 digest of 16 MiB.
void BM_Sha3_256(benchmark::State& state) {
    hash_16mib<dc::Sha3_256>(state);
}
BENCHMARK(BM_Sha3_256)->Unit(benchmark::kMillisecond);

/// Calculates the BLAKE2b-512 digest of 16 MiB.
void BM_Blake2b(benchmark::State& state) {
    hash_16mib<dc::Blake2b>(state);
}
BENCHMARK(BM_Blake2b)->Unit(benchmark::kMillisecond);

/// Calculates the BLAKE3 digest of 16 MiB.
void BM_Blake3(benchmark::State& state) {
    hash_16mib<dc::Blake3>(state);
}
BENCHMARK(BM_Blake3)->Unit(benchmark::kMillisecond);

}  // namespace
