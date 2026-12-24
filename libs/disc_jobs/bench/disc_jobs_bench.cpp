// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the ripper: the gap plan, the WAV writer, the HDCD scan, the rip of an album from an emulated disc
// (the rip, the routing into the files and the CRCs) with and without the FLAC encode, and the CD+G and MIDI files.

#include <deckcast/cd/cdg.hpp>
#include <deckcast/disc_jobs/gap_plan.hpp>
#include <deckcast/disc_jobs/hdcd_scan.hpp>
#include <deckcast/disc_jobs/karaoke.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>
#include <deckcast/disc_jobs/wav_writer.hpp>

#include <benchmark/benchmark.h>

#include "emulated_disc.hpp"
#include "hdcd_audio.hpp"
#include "raw_disc.hpp"
#include "scratch_dir.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace {

using namespace dc;
using fs_jobs::test::ScratchDir;

/// Plans the files of a 99-track disc.
void BM_PlanTrackFiles99Tracks(benchmark::State& state) {
    cd::Toc toc;
    std::vector<s32> pregaps;
    for (int i = 0; i < 99; ++i) {
        cd::TocTrack t;
        t.number = i + 1;
        t.lba = i * 3000;
        toc.tracks.push_back(t);
        pregaps.push_back(i == 0 ? 0 : 150);
    }
    toc.leadout = 99 * 3000;
    for (auto _ : state) {
        benchmark::DoNotOptimize(disc_jobs::plan_track_files(toc, pregaps, disc_jobs::GapMode::append_to_next));
    }
}
BENCHMARK(BM_PlanTrackFiles99Tracks);

/// Writes 10 s of CD audio to a WAV file, in blocks of 16 sectors as the rip gives them.
void BM_WavWriter10Seconds(benchmark::State& state) {
    const ScratchDir dir("dc_bench_wav");
    const std::vector<u8> block(16 * 2352, 0x5A);
    const int blocks = 10 * 75 / 16;
    for (auto _ : state) {
        auto writer = disc_jobs::WavWriter::create(dir.path() / "bench.wav");
        for (int i = 0; i < blocks; ++i) {
            benchmark::DoNotOptimize(writer.value().write(block).ok());
        }
        benchmark::DoNotOptimize(writer.value().finish().ok());
    }
    state.SetBytesProcessed(state.iterations() * blocks * static_cast<s64>(block.size()));
}
BENCHMARK(BM_WavWriter10Seconds)->Unit(benchmark::kMillisecond);

/// Finds HDCD in 10 seconds of CD audio with HDCD codes, in blocks of 26 sectors as the rip gives them.
void BM_HdcdScan10Seconds(benchmark::State& state) {
    const auto audio = disc_jobs::test::hdcd_bytes(10.0);
    constexpr usize block = 26 * 2352;
    for (auto _ : state) {
        disc_jobs::HdcdScan scan;
        for (usize p = 0; p < audio.size(); p += block) {
            scan.add(std::span<const u8>(audio).subspan(p, std::min(block, audio.size() - p)));
        }
        benchmark::DoNotOptimize(scan.report());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(audio.size()));
}
BENCHMARK(BM_HdcdScan10Seconds)->Unit(benchmark::kMillisecond);

/// Writes the decoded 24-bit WAV file of 10 seconds of CD audio with HDCD codes.
void BM_WriteHdcdWav10Seconds(benchmark::State& state) {
    const ScratchDir dir("dc_bench_hdcd");
    const auto cd = dir.path() / "cd.wav";
    {
        auto w = disc_jobs::WavWriter::create(cd);
        if (!w.ok() || !w.value().write(disc_jobs::test::hdcd_bytes(10.0)).ok() || !w.value().finish().ok()) {
            state.SkipWithError("Cannot write the input file");
            return;
        }
    }
    for (auto _ : state) {
        auto made = disc_jobs::write_hdcd_wav(cd, dir.path() / "out.wav");
        benchmark::DoNotOptimize(made);
    }
    state.SetBytesProcessed(state.iterations() * 441000 * 4);
}
BENCHMARK(BM_WriteHdcdWav10Seconds)->Unit(benchmark::kMillisecond);

/// Rips an album of 10 s (three tracks) from an emulated disc. Argument 0 keeps WAV files, 1 encodes FLAC, 2 keeps WAV
/// files with test and copy.
void BM_RipAlbum10Seconds(benchmark::State& state) {
    const ScratchDir dir("dc_bench_rip");
    cd::test::EmulatedDisc disc({0, 250, 500}, 750);
    auto info = disc_jobs::identify_disc(disc.toc, {}, std::nullopt).value();
    info.pregaps = {0, 75, 75};
    const auto album = disc_jobs::empty_album(1, 3);
    disc_jobs::RipSettings settings;
    settings.output_dir = dir.path();
    settings.overwrite = true;
    settings.write_cue = false;
    settings.write_log = false;
    settings.date = "bench";
    if (state.range(0) != 1) {
        settings.codec = std::nullopt;
    }
    settings.test_and_copy = state.range(0) == 2;
    for (auto _ : state) {
        cd::test::EmulatedReader reader(disc, true);
        auto report = disc_jobs::rip_album(reader, info, album, settings, std::nullopt);
        benchmark::DoNotOptimize(report.ok());
    }
    state.SetBytesProcessed(state.iterations() * 750 * 2352);
}
BENCHMARK(BM_RipAlbum10Seconds)->Arg(0)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// The sectors of one minute.
constexpr s32 kMinute = 60 * 75;

/// Makes a TOC of one minute with three audio tracks.
cd::Toc minute_toc(bool audio) {
    cd::Toc toc;
    for (const s32 lba : {0, 1500, 3000}) {
        cd::TocTrack t;
        t.number = static_cast<int>(toc.tracks.size()) + 1;
        t.lba = lba;
        t.audio = audio;
        toc.tracks.push_back(t);
    }
    toc.leadout = kMinute;
    return toc;
}

/// Measures the .cdg files of one minute of an emulated CD+G disc: the reads, the decode and the writes.
void BM_RipCdgMinute(benchmark::State& state) {
    const ScratchDir dir("dc_bench_cdg");
    disc_jobs::test::RawDisc disc(kMinute);
    disc.set_subchannel(cd::encode_rw(disc_jobs::test::make_cdg_packs(kMinute), cd::RwLayout::swap_delay));
    const auto toc = minute_toc(true);
    const disc_jobs::CdgFormat format{cd::SubchannelMode::raw, cd::RwLayout::swap_delay, 0};
    const std::vector<disc_jobs::TrackFile> files{
        {0, 1, 0, 1500, 0, 0}, {1, 2, 1500, 3000, 1500, 0}, {2, 3, 3000, kMinute, 3000, 0}};
    const std::vector<std::filesystem::path> outputs{dir.path() / "1.cdg", dir.path() / "2.cdg", dir.path() / "3.cdg"};
    disc_jobs::CdgSettings settings;
    settings.overwrite = true;
    for (auto _ : state) {
        benchmark::DoNotOptimize(disc_jobs::rip_cdg(disc, toc, format, files, outputs, settings));
    }
    state.SetItemsProcessed(static_cast<s64>(state.iterations()) * kMinute);
}
BENCHMARK(BM_RipCdgMinute)->Unit(benchmark::kMillisecond);

/// Measures the .mid files of one minute of an emulated CD+MIDI disc with a dense MIDI stream (110
/// bytes in each 12 packs): the reads, the decode, the MIDI parse and the writes.
void BM_RipMidiMinute(benchmark::State& state) {
    const ScratchDir dir("dc_bench_midi");
    std::vector<cd::MidiByte> bytes;
    const auto packs = static_cast<u64>(kMinute) * 4;
    for (u64 p = 0; p < packs; p += 2) {
        bytes.push_back({p, static_cast<u8>(0x90 | (p % 16))});
        bytes.push_back({p, static_cast<u8>(p % 128)});
        bytes.push_back({p, static_cast<u8>((p / 3) % 128)});
    }
    disc_jobs::test::RawDisc disc(kMinute);
    disc.set_subchannel(cd::encode_rw(cd::pack_midi(bytes, packs), cd::RwLayout::swap_delay));
    const auto toc = minute_toc(true);
    disc_jobs::CdgFormat format{cd::SubchannelMode::raw, cd::RwLayout::swap_delay, 0};
    format.midi_packs = 1;
    const std::vector<disc_jobs::TrackFile> files{
        {0, 1, 0, 1500, 0, 0}, {1, 2, 1500, 3000, 1500, 0}, {2, 3, 3000, kMinute, 3000, 0}};
    const std::vector<std::filesystem::path> outputs{dir.path() / "1.cdg", dir.path() / "2.cdg", dir.path() / "3.cdg"};
    disc_jobs::CdgSettings settings;
    settings.overwrite = true;
    for (auto _ : state) {
        benchmark::DoNotOptimize(disc_jobs::rip_cdg(disc, toc, format, files, outputs, settings));
    }
    state.SetItemsProcessed(static_cast<s64>(state.iterations()) * kMinute);
}
BENCHMARK(BM_RipMidiMinute)->Unit(benchmark::kMillisecond);

}  // namespace
