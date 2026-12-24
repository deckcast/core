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

/// Derives a key from a password with the number of iterations that a PIN of dc_app uses.
void BM_Pbkdf2(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::pbkdf2_sha256("4711", "00112233445566778899aabbccddeeff", 100'000));
    }
}
BENCHMARK(BM_Pbkdf2)->Unit(benchmark::kMillisecond);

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
        } else if constexpr (requires { h.value128(); }) {
            benchmark::DoNotOptimize(h.value128());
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

/// Calculates Adler-32 of 16 MiB.
void BM_Adler32(benchmark::State& state) {
    hash_16mib<dc::Adler32>(state);
}
BENCHMARK(BM_Adler32)->Unit(benchmark::kMillisecond);

/// Calculates CRC-32C of 16 MiB.
void BM_Crc32c(benchmark::State& state) {
    hash_16mib<dc::Crc32c>(state);
}
BENCHMARK(BM_Crc32c)->Unit(benchmark::kMillisecond);

/// Calculates the CRC-32 of zlib of 16 MiB.
void BM_Crc32(benchmark::State& state) {
    hash_16mib<dc::Crc32>(state);
}
BENCHMARK(BM_Crc32)->Unit(benchmark::kMillisecond);

/// Calculates SHA-224 of 16 MiB.
void BM_Sha224(benchmark::State& state) {
    hash_16mib<dc::Sha224>(state);
}
BENCHMARK(BM_Sha224)->Unit(benchmark::kMillisecond);

/// Calculates SHA-384 of 16 MiB.
void BM_Sha384(benchmark::State& state) {
    hash_16mib<dc::Sha384>(state);
}
BENCHMARK(BM_Sha384)->Unit(benchmark::kMillisecond);

/// Calculates SHA-512/256 of 16 MiB.
void BM_Sha512_256(benchmark::State& state) {
    hash_16mib<dc::Sha512_256>(state);
}
BENCHMARK(BM_Sha512_256)->Unit(benchmark::kMillisecond);

/// Calculates SHA3-512 of 16 MiB.
void BM_Sha3_512(benchmark::State& state) {
    hash_16mib<dc::Sha3_512>(state);
}
BENCHMARK(BM_Sha3_512)->Unit(benchmark::kMillisecond);

/// Calculates BLAKE2s of 16 MiB.
void BM_Blake2s(benchmark::State& state) {
    hash_16mib<dc::Blake2s>(state);
}
BENCHMARK(BM_Blake2s)->Unit(benchmark::kMillisecond);

/// Calculates MD4 of 16 MiB.
void BM_Md4(benchmark::State& state) {
    hash_16mib<dc::Md4>(state);
}
BENCHMARK(BM_Md4)->Unit(benchmark::kMillisecond);

/// Calculates MD5 of 16 MiB.
void BM_Md5(benchmark::State& state) {
    hash_16mib<dc::Md5>(state);
}
BENCHMARK(BM_Md5)->Unit(benchmark::kMillisecond);

/// Calculates the ED2K hash of 16 MiB.
void BM_Ed2k(benchmark::State& state) {
    hash_16mib<dc::Ed2k>(state);
}
BENCHMARK(BM_Ed2k)->Unit(benchmark::kMillisecond);

/// Calculates XXH3 (64 and 128 bits) of 16 MiB.
void BM_Xxh3(benchmark::State& state) {
    hash_16mib<dc::Xxh3>(state);
}
BENCHMARK(BM_Xxh3)->Unit(benchmark::kMillisecond);

}  // namespace
