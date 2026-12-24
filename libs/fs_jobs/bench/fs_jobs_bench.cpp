// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs_jobs/data_build.hpp>
#include <deckcast/fs_jobs/drive_image.hpp>
#include <deckcast/fs_jobs/image_browse.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>
#include <deckcast/fs_jobs/mp3_disc.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include <benchmark/benchmark.h>

#include "scratch_dir.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc;
using fs_jobs::ChecksumKind;
using fs_jobs::ChecksumKinds;

/// The size of the test files.
constexpr usize kBytes = usize{16} << 20U;

/// Writes a file of kBytes with a pattern.
void write_pattern(const std::filesystem::path& file) {
    std::vector<char> bytes(kBytes);
    for (usize i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<char>(i * 131 + (i >> 9U));
    }
    std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

/// Converts a 16 MiB ISO file to BIN/CUE: each sector is encoded as a raw Mode 1 sector. With argument 1 it also
/// writes the MD5, SHA-1 and SHA-256 checksum files.
void BM_ConvertImage16MiB(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_convert");
    fs_jobs::ImageConvertSettings settings;
    settings.input = dir.path() / "in.iso";
    settings.output = dir.path() / "out.cue";
    settings.overwrite = true;
    if (state.range(0) != 0) {
        settings.checksums =
            ChecksumKinds{}.with(ChecksumKind::md5).with(ChecksumKind::sha1).with(ChecksumKind::sha256);
    }
    write_pattern(settings.input);
    fs_jobs::ImageConvertJob job(settings);
    for (auto _ : state) {
        if (!job.run().ok()) {
            state.SkipWithError("The conversion failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(kBytes));
}
BENCHMARK(BM_ConvertImage16MiB)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Calculates all digests of a 16 MiB file in one read.
void BM_AllChecksums16MiB(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_checksums");
    const auto file = dir.path() / "in.bin";
    write_pattern(file);
    for (auto _ : state) {
        const auto digests = fs_jobs::digest_file(file, ChecksumKinds::all());
        if (!digests.ok()) {
            state.SkipWithError("The checksum failed");
            break;
        }
        benchmark::DoNotOptimize(digests.value().hex.size());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(kBytes));
}
BENCHMARK(BM_AllChecksums16MiB)->Unit(benchmark::kMillisecond);

/// Writes a 16 MiB image file to two drives in memory and verifies them.
void BM_UsbWrite16MiBTwoDrives(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_usb");
    const auto file = dir.path() / "in.img";
    write_pattern(file);
    fs::MemoryDrive first(kBytes * 2);
    fs::MemoryDrive second(kBytes * 2);
    fs_jobs::UsbWriteJob job(file, {{"first", &first}, {"second", &second}});
    for (auto _ : state) {
        const auto result = job.run();
        if (!result.ok() || !result.value().ok()) {
            state.SkipWithError("The write failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(kBytes));
}
BENCHMARK(BM_UsbWrite16MiBTwoDrives)->Unit(benchmark::kMillisecond);

/// Reads a 16 MiB drive in memory into an image file and verifies the file.
void BM_DriveRead16MiB(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_drive");
    fs::MemoryDrive drive(kBytes, 512, 0x5A);
    fs_jobs::DriveReadJob job(drive, {dir.path() / "out.img", fs_jobs::DriveImageFormat::raw, true});
    for (auto _ : state) {
        if (!job.run().ok()) {
            state.SkipWithError("The read failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(kBytes));
}
BENCHMARK(BM_DriveRead16MiB)->Unit(benchmark::kMillisecond);

/// Extracts all files of a 16 MiB volume (one file of 16 MiB and 64 small files) with the image browser: from an ISO
/// file (argument 0) and from a BIN/CUE copy with raw 2352-byte sectors (argument 1).
void BM_ExtractImage16MiB(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_extract");
    const std::vector<u8> big(kBytes, 'x');
    const std::vector<u8> small(3000, 's');
    auto image = dir.path() / "in.iso";
    {
        fs::IsoBuilder builder;
        const fs::DateTime date{2026, 12, 14, 0, 0, 0, 0};
        (void)builder.add_file("/big.bin", big.size(), date, fs::bytes_reader(big));
        for (int i = 0; i < 64; ++i) {
            (void)builder.add_file("/small/file " + std::to_string(i) + ".txt", small.size(), date,
                                   fs::bytes_reader(small));
        }
        auto sink = fs::FileSink::create(image, 2048);
        if (!sink.ok() || !builder.build(*sink.value(), {}).ok()) {
            state.SkipWithError("The ISO build failed");
            return;
        }
    }
    if (state.range(0) == 1) {
        fs_jobs::ImageConvertSettings settings;
        settings.input = image;
        settings.output = dir.path() / "copy.cue";
        if (!fs_jobs::ImageConvertJob(settings).run().ok()) {
            state.SkipWithError("The BIN/CUE copy failed");
            return;
        }
        image = settings.output;
    }
    for (auto _ : state) {
        auto browser = fs_jobs::open_image_browser(image);
        if (!browser.ok() || !browser.value()->extract("/", dir.path() / "out").ok()) {
            state.SkipWithError("The extract failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(big.size() + 64 * small.size()));
}
BENCHMARK(BM_ExtractImage16MiB)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Builds a data image of 200 files (16 MiB) with ISO 9660, Joliet and UDF.
void BM_BuildDataImage16MiB(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_build");
    std::filesystem::create_directories(dir.path() / "tree");
    const std::vector<char> block(80U << 10U, 'e');
    for (int i = 0; i < 200; ++i) {
        std::ofstream(dir.path() / "tree" / ("file " + std::to_string(i) + ".bin"), std::ios::binary)
            .write(block.data(), static_cast<std::streamsize>(block.size()));
    }
    fs_jobs::DataBuildSettings settings;
    settings.sources = {dir.path() / "tree"};
    settings.output = dir.path() / "data.iso";
    settings.systems = fs_jobs::FileSystems::iso9660_joliet_udf;
    settings.overwrite = true;
    for (auto _ : state) {
        if (!fs_jobs::DataBuildJob(settings).run().ok()) {
            state.SkipWithError("The build failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(200 * block.size()));
}
BENCHMARK(BM_BuildDataImage16MiB)->Unit(benchmark::kMillisecond);

/// Checks 250 MP3 files of 64 KiB each (CBR frames without a tag, the slowest scan), as the plan of an MP3 disc
/// does each time the list changes.
void BM_CheckMp3Disc250Files(benchmark::State& state) {
    const fs_jobs::test::ScratchDir dir("dc_bench_mp3_disc");
    std::vector<u8> frames;
    while (frames.size() + 417 <= 64 * 1024) {
        const usize at = frames.size();
        frames.resize(at + 417, 0x55);
        frames[at] = 0xFF;
        frames[at + 1] = 0xFB;
        frames[at + 2] = 0x90;
        frames[at + 3] = 0x40;
    }
    std::vector<std::string> folders;
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    for (int i = 0; i < 250; ++i) {
        const std::string folder = "/Album " + std::to_string(i / 12);
        if (i % 12 == 0) {
            folders.push_back(folder);
        }
        const auto disk = dir.path() / ("song" + std::to_string(i) + ".mp3");
        std::ofstream(disk, std::ios::binary)
            .write(reinterpret_cast<const char*>(frames.data()), static_cast<std::streamsize>(frames.size()));
        files.emplace_back(folder + "/" + fs_jobs::numbered_name("Song.mp3", static_cast<usize>(i % 12), 12), disk);
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(fs_jobs::check_mp3_disc(folders, files));
    }
    state.SetItemsProcessed(state.iterations() * 250);
}
BENCHMARK(BM_CheckMp3Disc250Files)->Unit(benchmark::kMillisecond);

/// Sorts 1000 file names in natural order and gives each its play number.
void BM_NumberMp3Names1000(benchmark::State& state) {
    std::vector<std::string> names;
    for (int i = 0; i < 1000; ++i) {
        names.push_back("Artist - Track " + std::to_string((i * 7919) % 1000) + ".mp3");
    }
    for (auto _ : state) {
        auto sorted = names;
        std::sort(sorted.begin(), sorted.end(),
                  [](const auto& a, const auto& b) { return fs_jobs::natural_less(a, b); });
        for (usize i = 0; i < sorted.size(); ++i) {
            benchmark::DoNotOptimize(fs_jobs::numbered_name(sorted[i], i, sorted.size()));
        }
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_NumberMp3Names1000);

}  // namespace
