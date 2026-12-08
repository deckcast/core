// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/subchannel.hpp>
#include <deckcast/cd/verify.hpp>

#include "../tests/emulated_disc.hpp"

#include <benchmark/benchmark.h>

#include <vector>

namespace {

/// Makes one second of CD audio (75 sectors) with changing bytes.
std::vector<std::uint8_t> one_second() {
    std::vector<std::uint8_t> out(75 * dc::cd::sector_bytes);
    std::uint32_t x = 1;
    for (auto& b : out) {
        x = x * 1103515245U + 12345U;
        b = static_cast<std::uint8_t>(x >> 16U);
    }
    return out;
}

/// The AccurateRip v1 and v2 checksums of one second of audio. Ripping needs much more than 1x speed.
void BM_AccurateRip(benchmark::State& state) {
    const auto audio = one_second();
    for (auto _ : state) {
        dc::cd::AccurateRipChecksum sum(audio.size() / 4, false, false);
        sum.update(audio);
        benchmark::DoNotOptimize(sum.v2());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(audio.size()));
}
BENCHMARK(BM_AccurateRip);

/// The CRC-32 of one second of audio.
void BM_Crc32(benchmark::State& state) {
    const auto audio = one_second();
    for (auto _ : state) {
        dc::cd::Crc32 crc;
        crc.update(audio);
        benchmark::DoNotOptimize(crc.value());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(audio.size()));
}
BENCHMARK(BM_Crc32);

/// Decodes the Q sub-channel of 75 sectors (one second) from raw P to W data.
void BM_DecodeQ(benchmark::State& state) {
    std::array<std::uint8_t, 96> raw{};
    for (std::size_t i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<std::uint8_t>(i * 37U);
    }
    for (auto _ : state) {
        for (int s = 0; s < 75; ++s) {
            benchmark::DoNotOptimize(dc::cd::decode_q(dc::cd::q_from_raw(raw)));
        }
    }
}
BENCHMARK(BM_DecodeQ);

/// Rips 10 s (750 sectors) of a clean emulated disc: two reads of each sector, the comparisons,
/// the checksums and the offset correction. The emulated disc costs time too.
void BM_SecureRip(benchmark::State& state) {
    dc::cd::test::EmulatedDisc disc({0}, 750);
    dc::cd::test::EmulatedReader reader(disc, true);
    dc::cd::RipOptions options;
    options.read_offset = 6;
    std::uint64_t bytes = 0;
    for (auto _ : state) {
        const auto rip = dc::cd::rip_track(reader, disc.toc, 0, options, [&](std::span<const std::uint8_t> part) {
            bytes += part.size();
            return dc::Result<void>{};
        });
        benchmark::DoNotOptimize(rip.ok());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(bytes));
}
BENCHMARK(BM_SecureRip)->Unit(benchmark::kMillisecond);

/// Verifies 10 s (750 sectors) of a clean emulated disc against its source, with a shift of 30
/// samples: the shift search, one read of each sector and the comparison. The emulated disc and
/// the source cost time too.
void BM_VerifyDisc(benchmark::State& state) {
    dc::cd::test::EmulatedDisc disc({0}, 750);
    dc::cd::test::EmulatedReader reader(disc, false);
    dc::cd::DiscLayout layout;
    dc::cd::BurnTrack track;
    track.sectors = 750;
    layout.tracks = {track};
    std::int64_t bytes = 0;
    for (auto _ : state) {
        std::int64_t position = 0;
        const dc::cd::BurnSource source = [&](std::span<std::uint8_t> out) {
            for (auto& byte : out) {
                byte = disc.byte_at(position++ + 120);
            }
            return dc::Result<void>{};
        };
        const auto report = dc::cd::verify_disc(reader, layout, source);
        benchmark::DoNotOptimize(report.ok());
        bytes += 750 * static_cast<std::int64_t>(dc::cd::sector_bytes);
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_VerifyDisc)->Unit(benchmark::kMillisecond);

}  // namespace
