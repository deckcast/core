// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ctdb.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/offset.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/subchannel.hpp>
#include <deckcast/cd/verify.hpp>

#include "../tests/emulated_disc.hpp"

#include <benchmark/benchmark.h>

#include <algorithm>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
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

/// Decodes the interleaved R to W data of one minute of audio (4500 sectors) into CD+G packs: the
/// work of a CD+G rip for each minute of a track.
void BM_DecodeRwMinute(benchmark::State& state) {
    std::vector<std::uint8_t> packs(4500 * dc::cd::subchannel_sector_bytes, 0);
    for (std::size_t p = 0; p < packs.size(); p += dc::cd::cdg_pack_bytes) {
        packs[p] = dc::cd::cdg_command;
        packs[p + 1] = static_cast<std::uint8_t>(p % 64);
        dc::cd::cdg_add_parity(std::span(packs).subspan(p, dc::cd::cdg_pack_bytes));
    }
    const auto raw = dc::cd::encode_rw(packs, dc::cd::RwLayout::swap_delay);
    for (auto _ : state) {
        auto out = dc::cd::decode_rw(raw, dc::cd::RwLayout::swap_delay);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(raw.size()));
}
BENCHMARK(BM_DecodeRwMinute);

/// Finds the layout of 600 sectors (8 seconds) of R to W data: six decodes and parity checks.
void BM_DetectRwLayout(benchmark::State& state) {
    std::vector<std::uint8_t> packs(600 * dc::cd::subchannel_sector_bytes, 0);
    for (std::size_t p = 0; p < packs.size(); p += dc::cd::cdg_pack_bytes) {
        packs[p] = dc::cd::cdg_command;
        packs[p + 1] = static_cast<std::uint8_t>(p % 64);
        dc::cd::cdg_add_parity(std::span(packs).subspan(p, dc::cd::cdg_pack_bytes));
    }
    const auto raw = dc::cd::encode_rw(packs, dc::cd::RwLayout::channel_delay_swap);
    for (auto _ : state) {
        auto found = dc::cd::detect_rw_layout(raw);
        benchmark::DoNotOptimize(found);
    }
}
BENCHMARK(BM_DetectRwLayout)->Unit(benchmark::kMillisecond);

/// Makes a TOC of one minute with three audio tracks, for the CTDB benchmarks.
dc::cd::Toc ctdb_minute_toc() {
    dc::cd::Toc toc;
    for (const std::int32_t lba : {0, 1500, 3000}) {
        dc::cd::TocTrack t;
        t.number = static_cast<int>(toc.tracks.size()) + 1;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = 4500;
    return toc;
}

/// Measures the CTDB checksums of one minute of audio, added in blocks of 26 sectors as a rip does.
void BM_CtdbAccumulateMinute(benchmark::State& state) {
    const auto toc = ctdb_minute_toc();
    std::vector<std::uint8_t> block(26 * dc::cd::sector_bytes);
    for (std::size_t i = 0; i < block.size(); ++i) {
        block[i] = static_cast<std::uint8_t>(i * 7U);
    }
    for (auto _ : state) {
        dc::cd::CtdbAccumulator acc(toc);
        while (!acc.complete()) {
            acc.add(block);
        }
        benchmark::DoNotOptimize(acc.complete());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 4500 *
                            static_cast<std::int64_t>(dc::cd::sector_bytes));
}
BENCHMARK(BM_CtdbAccumulateMinute)->Unit(benchmark::kMillisecond);

/// Measures the CTDB check of three tracks: the checksum at each of the 11761 shifts of each track.
void BM_CtdbMatchThreeTracks(benchmark::State& state) {
    dc::cd::CtdbAccumulator acc(ctdb_minute_toc());
    std::vector<std::uint8_t> block(26 * dc::cd::sector_bytes, 3);
    while (!acc.complete()) {
        acc.add(block);
    }
    dc::cd::CtdbData data;
    data.found = true;
    dc::cd::CtdbEntry entry;
    entry.toc = "x";
    entry.confidence = 1;
    entry.track_crcs = {1, 2, 3};
    data.entries = {entry};
    for (auto _ : state) {
        benchmark::DoNotOptimize(acc.match(data));
    }
}
BENCHMARK(BM_CtdbMatchThreeTracks)->Unit(benchmark::kMillisecond);

/// Measures the CTDB checksums and the syndromes of the repair data of one minute of audio.
void BM_CtdbSyndromesMinute(benchmark::State& state) {
    const auto toc = ctdb_minute_toc();
    std::vector<std::uint8_t> block(26 * dc::cd::sector_bytes);
    for (std::size_t i = 0; i < block.size(); ++i) {
        block[i] = static_cast<std::uint8_t>(i * 7U);
    }
    for (auto _ : state) {
        dc::cd::CtdbAccumulator acc(toc, true);
        while (!acc.complete()) {
            acc.add(block);
        }
        benchmark::DoNotOptimize(acc.complete());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 4500 *
                            static_cast<std::int64_t>(dc::cd::sector_bytes));
}
BENCHMARK(BM_CtdbSyndromesMinute)->Unit(benchmark::kMillisecond);

/// Measures the search for the shift of an entry over the 11759 shifts, and the repair of a minute
/// of audio with 16 rows of repair data and no errors.
void BM_CtdbCheckAndRepair(benchmark::State& state) {
    const auto toc = ctdb_minute_toc();
    std::vector<std::uint8_t> block(26 * dc::cd::sector_bytes);
    for (std::size_t i = 0; i < block.size(); ++i) {
        block[i] = static_cast<std::uint8_t>(i * 13U + i / 4093U);
    }
    dc::cd::CtdbAccumulator acc(toc, true);
    while (!acc.complete()) {
        acc.add(block);
    }
    dc::cd::CtdbEntry entry;
    entry.toc = dc::cd::ctdb_toc(toc);
    entry.crc32 = acc.disc_crc(0);
    const auto first = acc.syndrome_bytes(16, 1, 0);
    for (std::size_t i = 0; i + 1 < first.size(); i += 2) {
        entry.syndrome.push_back(static_cast<std::uint16_t>(first[i] | (first[i + 1] << 8U)));
    }
    entry.syndrome[3] ^= 1;  // No shift has zero errors, so the search looks at all shifts.
    const auto parity = acc.syndrome_bytes(16, dc::cd::ctdb_stride_words, 0);
    for (auto _ : state) {
        benchmark::DoNotOptimize(acc.check(entry));
        benchmark::DoNotOptimize(acc.repair(entry, 0, parity));
    }
}
BENCHMARK(BM_CtdbCheckAndRepair)->Unit(benchmark::kMillisecond);

/// Measures the key disc search of the read offset over 12 tracks at all 6001 shifts.
void BM_FindReadOffsets(benchmark::State& state) {
    const std::int32_t range = dc::cd::offset_search_range;
    const auto sectors = static_cast<std::size_t>(2 * dc::cd::offset_margin_sectors(range) + 1);
    std::vector<std::vector<std::uint8_t>> raw(12, std::vector<std::uint8_t>(sectors * dc::cd::sector_bytes));
    for (std::size_t t = 0; t < raw.size(); ++t) {
        for (std::size_t i = 0; i < raw[t].size(); ++i) {
            raw[t][i] = static_cast<std::uint8_t>(i * 31U + t);
        }
    }
    dc::cd::AccurateRipEntry entry;
    entry.tracks.assign(12, {5, 1, 0x12345678U});
    const std::vector<dc::cd::AccurateRipEntry> entries = {entry};
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::cd::find_read_offsets(entries, entry.id, raw, range));
    }
}
BENCHMARK(BM_FindReadOffsets)->Unit(benchmark::kMicrosecond);

/// The MD5 digest of one second of audio, as the DDP checksum files need it.
void BM_Md5(benchmark::State& state) {
    const auto audio = one_second();
    for (auto _ : state) {
        dc::cd::Md5 md5;
        md5.update(audio);
        benchmark::DoNotOptimize(md5.finish());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(audio.size()));
}
BENCHMARK(BM_Md5);

/// Gives a layout with 99 tracks of 5 seconds, each with an ISRC and a pregap after track 1.
dc::cd::DiscLayout ninety_nine_tracks() {
    dc::cd::DiscLayout layout;
    for (int i = 0; i < 99; ++i) {
        dc::cd::BurnTrack track;
        track.sectors = 375;
        track.pregap = i == 0 ? 0 : 150;
        track.isrc = "USABC26" + std::to_string(10000 + i).substr(0, 5);
        layout.tracks.push_back(track);
    }
    layout.mcn = "0123456789012";
    return layout;
}

/// Makes the PQ file of a disc with 99 tracks.
void BM_DdpMakePq(benchmark::State& state) {
    const auto layout = ninety_nine_tracks();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::cd::make_ddp_pq(layout));
    }
}
BENCHMARK(BM_DdpMakePq);

/// Reads the PQ file of a disc with 99 tracks.
void BM_DdpParsePq(benchmark::State& state) {
    const auto pq = dc::cd::make_ddp_pq(ninety_nine_tracks());
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::cd::parse_ddp_pq(pq));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(pq.size()));
}
BENCHMARK(BM_DdpParsePq);

/// Writes a DDP fileset of one minute of audio with the checksum files to a temporary directory.
void BM_DdpWriteMinute(benchmark::State& state) {
    dc::cd::DiscLayout layout;
    dc::cd::BurnTrack track;
    track.sectors = 60 * 75;
    layout.tracks = {track};
    const auto audio = one_second();
    auto source = [&audio](std::span<std::uint8_t> part) -> dc::Result<void> {
        for (std::size_t i = 0; i < part.size(); i += audio.size()) {
            const std::size_t n = std::min(audio.size(), part.size() - i);
            std::copy_n(audio.begin(), n, part.begin() + static_cast<std::ptrdiff_t>(i));
        }
        return {};
    };
    const auto dir = std::filesystem::temp_directory_path() / "dc_cd_bench_ddp";
    for (auto _ : state) {
        if (!dc::cd::write_ddp(dir, layout, source).ok()) {
            state.SkipWithError("write_ddp failed");
            break;
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(60 * 75) *
                            static_cast<std::int64_t>(dc::cd::sector_bytes));
}
BENCHMARK(BM_DdpWriteMinute)->Unit(benchmark::kMillisecond);

}  // namespace
