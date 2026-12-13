// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

/// Writes a file of n MiB in the temporary folder and gives its path.
std::filesystem::path make_file(dc::s64 mib) {
    const auto path = std::filesystem::temp_directory_path() / ("dc_base_bench_" + std::to_string(mib) + ".bin");
    std::vector<char> chunk(1 << 20, 'a');
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    for (dc::s64 i = 0; i < mib; ++i) {
        out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    return path;
}

}  // namespace

/// Reads a whole track file into memory, as a deck does when it loads a track from a removable drive.
/// The argument is the size in MiB: 10 (an MP3) and 50 (a FLAC). The file is in the cache of the
/// system, so this measures the copy cost of core, not the speed of the drive.
void BM_ReadFileBytes(benchmark::State& state) {
    const auto path = make_file(state.range(0));
    for (auto _ : state) {
        auto bytes = dc::read_file_bytes(path);
        benchmark::DoNotOptimize(bytes);
    }
    state.SetBytesProcessed(static_cast<dc::s64>(state.iterations()) * state.range(0) * (1 << 20));
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
BENCHMARK(BM_ReadFileBytes)->Arg(10)->Arg(50)->Unit(benchmark::kMillisecond);
