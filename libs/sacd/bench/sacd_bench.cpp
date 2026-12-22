// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dsp/dsd.hpp>
#include <deckcast/sacd/check.hpp>
#include <deckcast/sacd/project_file.hpp>
#include <deckcast/sacd/render.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace sacd = dc::sacd;

namespace {

/// Makes a large project: a disc with a stereo and a 6-channel area of 255 tracks each, with titles, ISRCs and 20
/// index points in each track.
sacd::Project large_project() {
    auto p = sacd::new_project("Bench");
    p.discs[0].image_name = "BENCH";
    sacd::Area multi;
    multi.kind = sacd::AreaKind::six;
    p.discs[0].multichannel = multi;
    for (auto* area : {&*p.discs[0].stereo, &*p.discs[0].multichannel}) {
        for (int t = 0; t < 255; ++t) {
            sacd::add_clip(p, *area, "track.dsf", 0, 2'250);
            auto& track = area->tracks.back();
            sacd::set_text(track.texts, 0, sacd::TextType::title, "Track " + std::to_string(t));
            track.isrc = "USABC2600001";
            for (dc::u64 i = 1; i <= 20; ++i) {
                track.indexes.push_back(track.start + i * 100);
            }
        }
    }
    return p;
}

/// Checks a large project (without a probe of files).
void BM_CheckProject(benchmark::State& state) {
    const auto p = large_project();
    sacd::CheckOptions options;
    options.files = false;
    for (auto _ : state) {
        benchmark::DoNotOptimize(sacd::check_project(p, options));
    }
}
BENCHMARK(BM_CheckProject);

/// Writes a large project to JSON and reads it back.
void BM_ProjectJson(benchmark::State& state) {
    const auto p = large_project();
    for (auto _ : state) {
        benchmark::DoNotOptimize(sacd::project_from_json(sacd::project_to_json(p)));
    }
}
BENCHMARK(BM_ProjectJson);

/// Makes interleaved stereo PCM at 88.2 kHz of a 1 kHz sine for a number of SACD frames.
std::vector<float> bench_sine(dc::u64 frames) {
    const auto n = static_cast<dc::usize>(frames * 88'200 / 75);
    std::vector<float> out(n * 2);
    for (dc::usize i = 0; i < n; ++i) {
        const auto v =
            static_cast<float>(0.25 * std::sin(6.283185307179586 * 1000.0 * static_cast<double>(i) / 88'200.0));
        out[2 * i] = v;
        out[2 * i + 1] = v;
    }
    return out;
}

/// Renders an area of two clips cut from a DSF file of 10 s (the path that keeps the DSD bits).
void BM_RenderCuts(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dc_sacd_bench.dsf";
    dc::formats::DsdAudio audio;
    audio.channels.assign(2, std::vector<dc::u8>(750 * sacd::kFrameBytes, 0x69));
    audio.samples = 750 * sacd::kFrameBytes * 8;
    if (!dc::formats::write_dsf(file, audio).ok()) {
        state.SkipWithError("Cannot write the test file.");
        return;
    }
    sacd::Project p;
    sacd::Area area;
    sacd::add_clip(p, area, file.string(), 0, 375);
    sacd::add_clip(p, area, file.string(), 375, 375);
    const sacd::ClipReadFn read = [](const sacd::Clip& clip, dc::u32 channels) {
        /// Reads the clip from its file.
        return sacd::read_clip(clip, channels);
    };
    for (auto _ : state) {
        benchmark::DoNotOptimize(sacd::render_area_audio(area, read));
    }
    std::filesystem::remove(file);
}
BENCHMARK(BM_RenderCuts)->Unit(benchmark::kMillisecond);

/// Converts 1 s of stereo PCM at 88.2 kHz to DSD64 through the clip reader.
void BM_RenderPcmClip(benchmark::State& state) {
    const auto file = std::filesystem::temp_directory_path() / "dc_sacd_bench.wav";
    { std::ofstream(file) << "RIFF"; }
    const auto pcm = bench_sine(75);
    const sacd::PcmReadFn read = [&](const std::string&, dc::u64, dc::u64) -> dc::Result<sacd::PcmBlock> {
        /// Gives the sine.
        return sacd::PcmBlock{88'200, 2, pcm};
    };
    const sacd::Clip clip{1, file.string(), 0, 75, 0.0F, 0, 0, dc::dsp::FadeCurve::linear};
    for (auto _ : state) {
        benchmark::DoNotOptimize(sacd::read_clip(clip, 2, read));
    }
    std::filesystem::remove(file);
}
BENCHMARK(BM_RenderPcmClip)->Unit(benchmark::kMillisecond);

}  // namespace
