// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ndi/convert.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <vector>

using dc::f32;
using dc::u32;
using dc::u8;

namespace {

/// Measures the conversion of a 1080p BGRA frame to 0xAARRGGBB pixels.
void BM_BgraToArgb1080p(benchmark::State& state) {
    const std::vector<u8> bytes(1920 * 1080 * 4, 0x80);
    dc::ndi::VideoFrame frame;
    frame.width = 1920;
    frame.height = 1080;
    frame.format = dc::ndi::PixelFormat::bgra;
    frame.data = bytes.data();
    std::vector<u32> argb;
    for (auto _ : state) {
        dc::ndi::to_argb(frame, argb);
        benchmark::DoNotOptimize(argb.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_BgraToArgb1080p);

/// Measures the conversion of a 1080p UYVY frame to 0xAARRGGBB pixels.
void BM_UyvyToArgb1080p(benchmark::State& state) {
    const std::vector<u8> bytes(1920 * 1080 * 2, 0x80);
    dc::ndi::VideoFrame frame;
    frame.width = 1920;
    frame.height = 1080;
    frame.format = dc::ndi::PixelFormat::uyvy;
    frame.data = bytes.data();
    std::vector<u32> argb;
    for (auto _ : state) {
        dc::ndi::to_argb(frame, argb);
        benchmark::DoNotOptimize(argb.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_UyvyToArgb1080p);

/// Measures the deinterleave of 1024 stereo frames.
void BM_Deinterleave(benchmark::State& state) {
    const std::vector<f32> in(2048, 0.25f);
    std::vector<f32> planar;
    for (auto _ : state) {
        dc::ndi::deinterleave(in, 2, planar);
        benchmark::DoNotOptimize(planar.data());
    }
    state.SetItemsProcessed(state.iterations() * 1024);
}
BENCHMARK(BM_Deinterleave);

}  // namespace
