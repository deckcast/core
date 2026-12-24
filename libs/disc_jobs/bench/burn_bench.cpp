// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the disc writes and the copy: the streams of a CUE sheet, the image of a copy, the verification, and
// the writes of data images and disc images to an emulated drive.

#include <deckcast/disc_jobs/cd_copy.hpp>
#include <deckcast/disc_jobs/cue_burn.hpp>
#include <deckcast/disc_jobs/data_burn.hpp>
#include <deckcast/disc_jobs/image_burn.hpp>
#include <deckcast/formats/wav.hpp>

#include <benchmark/benchmark.h>

#include "emulated_burner.hpp"
#include "emulated_disc.hpp"
#include "scratch_dir.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <vector>

namespace {

using namespace dc;
using fs_jobs::test::ScratchDir;

/// Gives the audio stream of a CUE sheet with a 30 s WAV file to the writer in 26-sector parts, as a
/// burn does: the decode and the conversion to 16-bit samples.
void BM_CueBurnStream30Seconds(benchmark::State& state) {
    ScratchDir dir("dc_bench_cue_burn");
    formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(usize{44100} * 30 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.25F * static_cast<f32>(std::sin(static_cast<f64>(i / 2) * 0.0627));
    }
    if (!formats::write_wav(dir.path() / "a.wav", audio, formats::SampleFormat::int16).ok()) {
        state.SkipWithError("Cannot write the WAV file");
        return;
    }
    std::ofstream(dir.path() / "a.cue") << "FILE a.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    auto plan = disc_jobs::read_cue_burn(dir.path() / "a.cue");
    if (!plan.ok()) {
        state.SkipWithError("Cannot plan the CUE sheet");
        return;
    }
    const auto sectors = static_cast<usize>(cd::layout_sectors(plan.value().layout));
    std::vector<u8> part(usize{26} * 2352);
    for (auto _ : state) {
        auto source = disc_jobs::burn_stream(plan.value());
        for (usize done = 0; done < sectors; done += 26) {
            const auto count = std::min<usize>(26, sectors - done);
            auto ok = source(std::span<u8>(part).first(count * 2352));
            benchmark::DoNotOptimize(ok.ok());
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(sectors * 2352));
}
BENCHMARK(BM_CueBurnStream30Seconds)->Unit(benchmark::kMillisecond);

/// Gives the audio stream and the R-W sub-channel of a CUE sheet with a 30 s CD+G BIN file (2448-byte
/// sectors), as the writer reads them: 26 sectors at a time.
void BM_CueBurnCdg30Seconds(benchmark::State& state) {
    ScratchDir dir("dc_bench_cue_burn_cdg");
    constexpr usize kSectors = 30 * 75;
    {
        std::vector<char> bytes(kSectors * 2448);
        for (usize i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<char>((i * 31U) & 0x3FU);
        }
        std::ofstream(dir.path() / "a.bin", std::ios::binary)
            .write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    std::ofstream(dir.path() / "a.cue") << "FILE a.bin BINARY\nTRACK 01 CDG\nINDEX 01 00:00:00\n";
    auto plan = disc_jobs::read_cue_burn(dir.path() / "a.cue");
    if (!plan.ok()) {
        state.SkipWithError("Cannot plan the CUE sheet");
        return;
    }
    std::vector<u8> audio(usize{26} * 2352);
    std::vector<u8> sub(usize{26} * 96);
    for (auto _ : state) {
        auto source = disc_jobs::burn_stream(plan.value());
        auto subcode = disc_jobs::burn_subcode(plan.value());
        for (usize done = 0; done < kSectors; done += 26) {
            const auto count = std::min<usize>(26, kSectors - done);
            benchmark::DoNotOptimize(source(std::span<u8>(audio).first(count * 2352)).ok());
            benchmark::DoNotOptimize(subcode(std::span<u8>(sub).first(count * 96)).ok());
        }
        benchmark::DoNotOptimize(sub.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(kSectors * 2448));
}
BENCHMARK(BM_CueBurnCdg30Seconds)->Unit(benchmark::kMillisecond);

/// Reads 10 s of a one-track emulated disc to a copy image: the layout scan, the secure read with two
/// reads of each sector, and the BIN file.
void BM_CopyImage10Seconds(benchmark::State& state) {
    ScratchDir dir("dc_bench_copy_image");
    cd::test::EmulatedDisc disc({0}, 750);
    cd::test::EmulatedReader reader(disc, true);
    disc_jobs::CopySource source;
    source.toc = disc.toc;
    source.reader = &reader;
    source.q = [](s32 lba) -> Result<cd::QSubchannel> {
        cd::QSubchannel q;
        q.crc_ok = true;
        q.kind = cd::QKind::position;
        q.track = 1;
        q.index = 1;
        q.absolute = lba;
        q.relative = lba;
        return q;
    };
    disc_jobs::CopySettings settings;
    settings.temp_dir = dir.path();
    settings.rip.defeat_cache = false;
    settings.scan.find_isrc = false;
    for (auto _ : state) {
        auto image = disc_jobs::read_copy_image(source, settings);
        benchmark::DoNotOptimize(image.value().layout.tracks.size());
    }
    state.SetBytesProcessed(state.iterations() * s64{750} * 2352);
}
BENCHMARK(BM_CopyImage10Seconds)->Unit(benchmark::kMillisecond);

/// Verifies 10 s of a one-track emulated disc against its image: the shift search, the comparison
/// of each sector, and the MD5 of the image and of the disc.
void BM_VerifyDisc10Seconds(benchmark::State& state) {
    cd::test::EmulatedDisc disc({0}, 750);
    cd::test::EmulatedReader reader(disc, false);
    cd::DiscLayout layout;
    cd::BurnTrack track;
    track.sectors = 750;
    layout.tracks.push_back(track);
    const auto audio = disc.bytes(0, s64{750} * 2352);
    for (auto _ : state) {
        usize position = 0;
        const cd::BurnSource source = [&](std::span<u8> out) -> Result<void> {
            std::copy_n(audio.begin() + static_cast<std::ptrdiff_t>(position), out.size(), out.begin());
            position += out.size();
            return {};
        };
        auto result = disc_jobs::verify_against(reader, layout, source);
        benchmark::DoNotOptimize(result.value().disc_md5.size());
    }
    state.SetBytesProcessed(state.iterations() * s64{750} * 2352);
}
BENCHMARK(BM_VerifyDisc10Seconds)->Unit(benchmark::kMillisecond);

/// Burns a 16 MiB data image file to an emulated DVD+R: the file read, the ISO check and the write.
void BM_BurnDataImage16MiB(benchmark::State& state) {
    const ScratchDir dir("dc_bench_data_burn");
    const auto file = dir.path() / "data.iso";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        const std::vector<char> block(1 << 20, 'd');
        for (int i = 0; i < 16; ++i) {
            out.write(block.data(), static_cast<std::streamsize>(block.size()));
        }
    }
    for (auto _ : state) {
        auto burner = std::make_shared<cd::test::BurnerState>();
        burner->profile = cd::profile::dvd_plus_r;
        burner->last_lead_out = 2295104;
        auto drive = cd::test::make_drive(burner);
        auto result = disc_jobs::DataBurnJob(drive, file, {}).run();
        if (!result.ok()) {
            state.SkipWithError("The burn failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * s64{16} * (1 << 20));
}
BENCHMARK(BM_BurnDataImage16MiB)->Unit(benchmark::kMillisecond);

/// Burns a CUE sheet with one Mode 1 track of 7200 raw sectors (about 16 MiB) to an emulated CD-R and verifies
/// it: the image read, the session-at-once write and the READ (10) compare of each data sector.
void BM_BurnDiscImage16MiB(benchmark::State& state) {
    const ScratchDir dir("dc_bench_disc_image");
    const auto& folder = dir.path();
    {
        std::ofstream out(folder / "data.bin", std::ios::binary | std::ios::trunc);
        std::vector<char> sector(2352, 'd');
        sector[15] = 1;
        for (int i = 0; i < 7200; ++i) {
            out.write(sector.data(), static_cast<std::streamsize>(sector.size()));
        }
    }
    std::ofstream(folder / "data.cue") << "FILE \"data.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n";
    disc_jobs::ImageBurnSettings settings;
    settings.verify = true;
    for (auto _ : state) {
        auto burner = std::make_shared<cd::test::BurnerState>();
        auto drive = cd::test::make_drive(burner);
        auto result = disc_jobs::ImageBurnJob(drive, folder / "data.cue", settings).run();
        if (!result.ok()) {
            state.SkipWithError("The burn failed");
            break;
        }
    }
    state.SetBytesProcessed(state.iterations() * s64{7200} * 2352);
}
BENCHMARK(BM_BurnDiscImage16MiB)->Unit(benchmark::kMillisecond);

}  // namespace
