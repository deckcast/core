// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "../tests/synthetic_mpeg.hpp"

#include <deckcast/vcd/writer.hpp>

#include <benchmark/benchmark.h>

namespace {

using namespace dc;

/// A sink that throws the sectors away, so that the benchmark does not measure the disk.
class NullSink final : public fs::BlockSink {
public:
    /// Gives the size of a raw sector.
    [[nodiscard]] u32 block_size() const noexcept override { return fs::kRawSectorBytes; }
    /// Reads one byte of each write.
    Result<void> write(u64, std::span<const u8> data) override {
        benchmark::DoNotOptimize(data.data());
        benchmark::ClobberMemory();
        return {};
    }
};

/// Gives the options of a stream of about one minute (20 MB).
vcd::synthetic::StreamOptions minute(bool super) {
    vcd::synthetic::StreamOptions options;
    options.groups = 120;
    options.packs_per_picture = 4;
    if (super) {
        options.mpeg2 = true;
        options.width = 480;
        options.height = 480;
        options.scan = true;
    }
    return options;
}

/// Reads a stream: the packs, the headers and the access points. Argument 1: a Super Video CD stream.
void BM_VcdScanStream(benchmark::State& state) {
    const vcd::synthetic::TempFolder folder("dc_vcd_bench_scan");
    const auto bytes = vcd::synthetic::make_stream(minute(state.range(0) != 0));
    const auto path = folder.file("a.mpg", bytes);
    for (auto _ : state) {
        auto file = vcd::PackFile::open(path);
        benchmark::DoNotOptimize(file.ok());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
}
BENCHMARK(BM_VcdScanStream)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Writes a disc of about one minute as raw sectors. Argument 1: a Super Video CD.
void BM_VcdWriteDisc(benchmark::State& state) {
    const vcd::synthetic::TempFolder folder("dc_vcd_bench_write");
    vcd::Disc disc;
    disc.kind = state.range(0) != 0 ? vcd::DiscKind::super_video_cd : vcd::DiscKind::video_cd;
    disc.tracks = {{folder.file("a.mpg", vcd::synthetic::make_stream(minute(state.range(0) != 0))), {}}};
    auto writer = vcd::DiscWriter::plan(disc);
    if (!writer.ok()) {
        state.SkipWithError(writer.error().message.c_str());
        return;
    }
    NullSink sink;
    for (auto _ : state) {
        auto ok = writer.value().write(sink);
        benchmark::DoNotOptimize(ok.ok());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(writer.value().sectors()) *
                            fs::kRawSectorBytes);
}
BENCHMARK(BM_VcdWriteDisc)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

}  // namespace
