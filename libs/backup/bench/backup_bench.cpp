// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/backup/encrypt.hpp>
#include <deckcast/backup/retention.hpp>
#include <deckcast/backup/schedule.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using dc::s64;
using dc::u8;
using dc::usize;

namespace {

/// Encrypts a file of 16 MiB with chunks of 1 MiB.
void BM_EncryptFile(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path();
    const auto plain = folder / "dc_backup_bench_plain";
    const auto encrypted = folder / "dc_backup_bench_enc";
    {
        std::ofstream out(plain, std::ios::binary | std::ios::trunc);
        const std::string block(usize{1} << 20, 'b');
        for (int i = 0; i < 16; ++i) {
            out.write(block.data(), static_cast<std::streamsize>(block.size()));
        }
    }
    std::array<u8, dc::backup::key_bytes> bytes{};
    const dc::backup::BackupKey key(bytes);
    for (auto _ : state) {
        auto result = dc::backup::encrypt_file(plain, encrypted, key);
        benchmark::DoNotOptimize(result);
    }
    state.SetBytesProcessed(state.iterations() * (s64{16} << 20));
    std::filesystem::remove(plain);
    std::filesystem::remove(encrypted);
}
BENCHMARK(BM_EncryptFile)->Unit(benchmark::kMillisecond);

/// Finds the next run of a daily schedule.
void BM_NextRun(benchmark::State& state) {
    const auto schedule = dc::backup::parse_cron("30 2 * * *").value();
    const auto zone = dc::backup::TimeZone::utc();
    s64 after = 1796891405000;
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::backup::next_run_ms(schedule, zone, after));
    }
}
BENCHMARK(BM_NextRun);

/// Selects the archives to keep from two years of daily archives.
void BM_ArchivesToKeep(benchmark::State& state) {
    std::vector<s64> times;
    for (int d = 0; d < 730; ++d) {
        times.push_back(1767580200000 + s64{d} * 86400000);
    }
    const auto zone = dc::backup::TimeZone::utc();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::backup::archives_to_keep(times, dc::backup::RetentionPolicy{}, zone));
    }
}
BENCHMARK(BM_ArchivesToKeep);

}  // namespace
