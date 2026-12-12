// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// Benchmarks of dc_stems. The test models multiply by constants, so the separator benchmarks
// measure the work around the network (STFT, segments, weights), not the network. Set
// DC_BENCH_STEMS_MODELS to a folder with real models to measure the full separation too.
#include <deckcast/base/types.hpp>
#include <deckcast/stems/spectrogram.hpp>
#include <deckcast/stems/stems.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <vector>

#include "../tests/stems_test_util.hpp"

using dc::f32;
using dc::s64;

namespace {

/// Transforms one Demucs segment (7.8 s of stereo) into its spectrogram.
void BM_DemucsSpectrogramForward(benchmark::State& state) {
    auto spec = dc::stems::DemucsSpectrogram::create(343980).value();
    const auto audio = dc::stems::test::music(343980, 2);  // Used as planar: the values do not matter.
    std::vector<f32> z(spec.spectrogram_size());
    for (auto _ : state) {
        spec.forward(audio, z);
        benchmark::DoNotOptimize(z.data());
    }
    state.SetItemsProcessed(state.iterations() * 343980);
}
BENCHMARK(BM_DemucsSpectrogramForward)->Unit(benchmark::kMillisecond);

/// Transforms one Demucs spectrogram back into audio.
void BM_DemucsSpectrogramInverse(benchmark::State& state) {
    auto spec = dc::stems::DemucsSpectrogram::create(343980).value();
    const auto audio = dc::stems::test::music(343980, 2);
    std::vector<f32> z(spec.spectrogram_size());
    spec.forward(audio, z);
    std::vector<f32> out(2 * 343980);
    for (auto _ : state) {
        std::fill(out.begin(), out.end(), 0.0F);
        spec.inverse_add(z, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * 343980);
}
BENCHMARK(BM_DemucsSpectrogramInverse)->Unit(benchmark::kMillisecond);

/// Transforms one MDX-Net chunk (UVR-MDX-NET-Inst_HQ_3 settings) forward and back.
void BM_MdxSpectrogramRoundTrip(benchmark::State& state) {
    auto spec = dc::stems::MdxSpectrogram::create(6144, 1024, 3072, 256).value();
    const auto audio = dc::stems::test::music(spec.chunk(), 2);
    std::vector<f32> z(spec.spectrogram_size());
    std::vector<f32> out(2 * spec.chunk());
    for (auto _ : state) {
        spec.forward(audio, z);
        spec.inverse(z, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(spec.chunk()));
}
BENCHMARK(BM_MdxSpectrogramRoundTrip)->Unit(benchmark::kMillisecond);

/// Separates 10 s of stereo with the 4-stem Demucs test model.
void BM_DemucsSeparateTestModel(benchmark::State& state) {
    const std::vector<std::filesystem::path> files{dc::stems::test::model("demucs_4stem.onnx")};
    auto sep = dc::stems::open_demucs(files).value();
    const auto audio = dc::stems::test::music(441000, 2);
    for (auto _ : state) {
        auto r = sep->separate(audio, 2, 44100);
        benchmark::DoNotOptimize(r.ok());
    }
    state.SetItemsProcessed(state.iterations() * 441000);
}
BENCHMARK(BM_DemucsSeparateTestModel)->Unit(benchmark::kMillisecond);

/// Separates 10 s of stereo with the MDX-Net test model.
void BM_MdxSeparateTestModel(benchmark::State& state) {
    dc::stems::MdxOptions options;
    options.n_fft = 2048;
    options.dim_f = 1024;
    options.dim_t = 16;
    auto sep = dc::stems::open_mdx(dc::stems::test::model("mdx_half.onnx"), options).value();
    const auto audio = dc::stems::test::music(441000, 2);
    for (auto _ : state) {
        auto r = sep->separate(audio, 2, 44100);
        benchmark::DoNotOptimize(r.ok());
    }
    state.SetItemsProcessed(state.iterations() * 441000);
}
BENCHMARK(BM_MdxSeparateTestModel)->Unit(benchmark::kMillisecond);

/// Separates 10 s of stereo with a real model from DC_BENCH_STEMS_MODELS: argument 0 is the
/// htdemucs.onnx (Demucs, 4 stems), 1 is UVR-MDX-NET-Inst_HQ_3.onnx.
void BM_RealModel(benchmark::State& state, const std::filesystem::path& file) {
    std::unique_ptr<dc::stems::Separator> sep;
    if (state.range(0) == 0) {
        const std::vector<std::filesystem::path> files{file};
        sep = dc::stems::open_demucs(files).value();
    } else {
        sep = dc::stems::open_mdx(file, *dc::stems::mdx_preset(file.filename().string())).value();
    }
    const auto audio = dc::stems::test::music(441000, 2);
    for (auto _ : state) {
        auto r = sep->separate(audio, 2, 44100);
        benchmark::DoNotOptimize(r.ok());
    }
    state.SetItemsProcessed(state.iterations() * 441000);
}

/// Adds the real-model benchmarks only when DC_BENCH_STEMS_MODELS names a folder with the files,
/// so that CI, which has no models, does not report them.
bool register_real_models() {
    const auto dir = dc::stems::test::environment("DC_BENCH_STEMS_MODELS");
    if (!dir) {
        return false;
    }
    const std::filesystem::path folder(*dir);
    const std::filesystem::path files[] = {folder / "htdemucs.onnx", folder / "UVR-MDX-NET-Inst_HQ_3.onnx"};
    for (s64 i = 0; i < 2; ++i) {
        const auto& file = files[i];
        if (std::filesystem::exists(file)) {
            benchmark::RegisterBenchmark("BM_RealModel", BM_RealModel, file)
                ->Arg(i)
                ->Unit(benchmark::kSecond)
                ->Iterations(1);
        }
    }
    return true;
}

const bool real_models_registered = register_real_models();

}  // namespace
