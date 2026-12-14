// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// Benchmarks of the compressed ISO formats and the virtual disks: the codecs, sequential reads and writes.

#include "../src/codecs.hpp"

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace {

using dc::s64;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;

/// The size of the test image: 16 MiB.
constexpr usize kImageBytes = usize{16} << 20;

/// Gives image bytes like a data disc: text-like sectors, random sectors and zero sectors.
std::vector<u8> image_bytes(usize size) {
    std::vector<u8> bytes(size);
    std::mt19937 random(11);
    for (usize s = 0; s < size / 2048; ++s) {
        u8* p = bytes.data() + s * 2048;
        switch (s % 5) {
            case 0:
            case 1:
                for (usize i = 0; i < 2048; ++i) {
                    p[i] = static_cast<u8>(static_cast<usize>("DeckCast Dub image "[i % 19]) + s % 3);
                }
                break;
            case 2:
                for (usize i = 0; i < 2048; ++i) {
                    p[i] = static_cast<u8>(random());
                }
                break;
            default: break;
        }
    }
    return bytes;
}

/// Gives the shared test image.
const std::vector<u8>& image() {
    static const std::vector<u8> bytes = image_bytes(kImageBytes);
    return bytes;
}

/// Gives a path in the temporary folder for a benchmark file.
std::filesystem::path bench_file(const std::string& name) {
    return std::filesystem::temp_directory_path() / ("dc_image_pack_bench_" + name);
}

/// Reads all blocks of a source, 64 KiB at a time.
void read_all(dc::fs::BlockSource& source, std::vector<u8>& buffer) {
    const u32 step = static_cast<u32>(buffer.size() / source.block_size());
    for (u64 b = 0; b < source.block_count(); b += step) {
        const auto n = static_cast<u32>(std::min<u64>(step, source.block_count() - b));
        if (!source.read(b, n, std::span<u8>(buffer.data(), usize{n} * source.block_size())).ok()) {
            return;
        }
    }
}

/// The compressed ISO formats of the benchmarks, by index.
constexpr std::array<dc::fs::PackedFormat, 6> kPacked{dc::fs::PackedFormat::cso,   dc::fs::PackedFormat::zso,
                                                      dc::fs::PackedFormat::dax,   dc::fs::PackedFormat::gzip,
                                                      dc::fs::PackedFormat::bzip2, dc::fs::PackedFormat::zip};

/// The virtual disk formats of the benchmarks, by index.
constexpr std::array<dc::fs::VirtualDiskFormat, 5> kDisks{
    dc::fs::VirtualDiskFormat::vhd, dc::fs::VirtualDiskFormat::vhdx, dc::fs::VirtualDiskFormat::vmdk,
    dc::fs::VirtualDiskFormat::vdi, dc::fs::VirtualDiskFormat::qcow2};

}  // namespace

/// Measures LZ4 compression of 2048-byte blocks (ZSO and CSO version 2 writes).
void BM_Lz4Compress(benchmark::State& state) {
    const auto& bytes = image();
    for (auto _ : state) {
        for (usize off = 0; off < bytes.size(); off += 2048) {
            benchmark::DoNotOptimize(dc::fs::detail::lz4_compress(std::span(bytes).subspan(off, 2048)));
        }
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(bytes.size()));
}
BENCHMARK(BM_Lz4Compress);

/// Measures LZ4 expansion of 2048-byte blocks (ZSO reads).
void BM_Lz4Decompress(benchmark::State& state) {
    const auto& bytes = image();
    std::vector<std::vector<u8>> blocks;
    for (usize off = 0; off < bytes.size(); off += 2048) {
        blocks.push_back(dc::fs::detail::lz4_compress(std::span(bytes).subspan(off, 2048)));
    }
    std::vector<u8> out(2048);
    for (auto _ : state) {
        for (const auto& block : blocks) {
            benchmark::DoNotOptimize(dc::fs::detail::lz4_decompress(block, out));
        }
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(bytes.size()));
}
BENCHMARK(BM_Lz4Decompress);

/// Measures a sequential read of a compressed ISO (the argument is the index in kPacked).
void BM_PackedRead(benchmark::State& state) {
    const auto format = kPacked[static_cast<usize>(state.range(0))];
    state.SetLabel(dc::fs::to_string(format));
    dc::fs::MemorySource source(image(), 2048);
    const auto file = bench_file(std::string("read.") + dc::fs::to_string(format));
    dc::fs::PackOptions options;
    options.format = format;
    options.level = 6;
    if (!dc::fs::write_packed_image(file, source, options).ok()) {
        state.SkipWithError("write failed");
        return;
    }
    std::vector<u8> buffer(usize{64} << 10);
    for (auto _ : state) {
        auto packed = dc::fs::open_packed_source(file);
        if (!packed.ok()) {
            state.SkipWithError("open failed");
            break;
        }
        read_all(*packed.value(), buffer);
    }
    std::filesystem::remove(file);
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(kImageBytes));
}
BENCHMARK(BM_PackedRead)->DenseRange(0, static_cast<int>(kPacked.size()) - 1)->Unit(benchmark::kMillisecond);

/// Measures a write of a compressed ISO (the argument is the index in kPacked).
void BM_PackedWrite(benchmark::State& state) {
    const auto format = kPacked[static_cast<usize>(state.range(0))];
    state.SetLabel(dc::fs::to_string(format));
    dc::fs::MemorySource source(image(), 2048);
    const auto file = bench_file(std::string("write.") + dc::fs::to_string(format));
    dc::fs::PackOptions options;
    options.format = format;
    options.level = 6;
    for (auto _ : state) {
        if (!dc::fs::write_packed_image(file, source, options).ok()) {
            state.SkipWithError("write failed");
            break;
        }
    }
    std::filesystem::remove(file);
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(kImageBytes));
}
BENCHMARK(BM_PackedWrite)->DenseRange(0, static_cast<int>(kPacked.size()) - 1)->Unit(benchmark::kMillisecond);

/// Measures a sequential read of a dynamic virtual disk (the argument is the index in kDisks).
void BM_VirtualDiskRead(benchmark::State& state) {
    const auto format = kDisks[static_cast<usize>(state.range(0))];
    state.SetLabel(dc::fs::to_string(format));
    dc::fs::MemorySource source(image(), 2048);
    const auto file = bench_file(std::string("read.") + dc::fs::to_string(format));
    dc::fs::VirtualDiskOptions options;
    options.format = format;
    if (!dc::fs::write_virtual_disk(file, source, options).ok()) {
        state.SkipWithError("write failed");
        return;
    }
    std::vector<u8> buffer(usize{64} << 10);
    for (auto _ : state) {
        auto disk = dc::fs::open_virtual_disk(file);
        if (!disk.ok()) {
            state.SkipWithError("open failed");
            break;
        }
        read_all(*disk.value(), buffer);
    }
    std::filesystem::remove(file);
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(kImageBytes));
}
BENCHMARK(BM_VirtualDiskRead)->DenseRange(0, static_cast<int>(kDisks.size()) - 1)->Unit(benchmark::kMillisecond);

/// Measures a write of a dynamic virtual disk (the argument is the index in kDisks).
void BM_VirtualDiskWrite(benchmark::State& state) {
    const auto format = kDisks[static_cast<usize>(state.range(0))];
    state.SetLabel(dc::fs::to_string(format));
    dc::fs::MemorySource source(image(), 2048);
    const auto file = bench_file(std::string("write.") + dc::fs::to_string(format));
    dc::fs::VirtualDiskOptions options;
    options.format = format;
    for (auto _ : state) {
        if (!dc::fs::write_virtual_disk(file, source, options).ok()) {
            state.SkipWithError("write failed");
            break;
        }
    }
    std::filesystem::remove(file);
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(kImageBytes));
}
BENCHMARK(BM_VirtualDiskWrite)->DenseRange(0, static_cast<int>(kDisks.size()) - 1)->Unit(benchmark::kMillisecond);
