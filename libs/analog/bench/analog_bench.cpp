// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/colour.hpp>
#include <deckcast/analog/disc_codes.hpp>
#include <deckcast/analog/efm.hpp>

#include <benchmark/benchmark.h>

#include <memory>

#include "analog_test_util.hpp"

namespace dc::analog {
namespace {

/// Gives the shape for the argument of a benchmark: 0 is NTSC and 1 is PAL.
const test::Shape& shape_of(const benchmark::State& state) {
    return state.range(0) == 0 ? test::kNtsc : test::kPal;
}

/// Writes a set of two frames with a colour ramp and opens it.
std::unique_ptr<Capture> make_capture(const test::ScratchFolder& folder, const test::Shape& shape, bool tape) {
    test::TbcSetOptions options;
    options.shape = shape;
    options.tape = tape;
    const auto file = test::write_tbc_set(folder, "bench", options,
                                          [](u32 row, f64 x) { return test::from_rgb(x / 1200, row / 700.0, 0.4); });
    auto capture = open_capture(file);
    return capture.ok() ? std::move(capture).value() : nullptr;
}

/// Measures the read of a frame from a .tbc file.
void BM_ReadFrame(benchmark::State& state) {
    const test::ScratchFolder folder;
    const auto capture = make_capture(folder, shape_of(state), false);
    CompositeFrame frame;
    for (auto _ : state) {
        benchmark::DoNotOptimize(capture->read(1, frame).ok());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_ReadFrame)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Measures the colour decode of a frame. The second argument is 1 for a tape, which needs no comb filter.
void BM_DecodeColour(benchmark::State& state) {
    const test::ScratchFolder folder;
    const auto capture = make_capture(folder, shape_of(state), state.range(1) != 0);
    CompositeFrame frame;
    if (!capture->read(1, frame).ok()) {
        state.SkipWithError("Cannot read the frame");
        return;
    }
    ColourDecoder decoder(capture->info());
    media::VideoPicture picture;
    for (auto _ : state) {
        decoder.decode(frame, picture);
        benchmark::DoNotOptimize(picture.y.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_DecodeColour)->Args({0, 0})->Args({1, 0})->Args({0, 1})->Args({1, 1})->Unit(benchmark::kMillisecond);

/// Measures the change of a picture to RGBA for the display.
void BM_ToRgba(benchmark::State& state) {
    media::VideoPicture picture;
    picture.resize(922, 576);
    std::fill(picture.y.begin(), picture.y.end(), u16{500});
    std::vector<u8> rgba;
    for (auto _ : state) {
        to_rgba(picture, rgba);
        benchmark::DoNotOptimize(rgba.data());
    }
}
BENCHMARK(BM_ToRgba)->Unit(benchmark::kMillisecond);

/// Measures the decode of the digital track. The argument is the distance between two wrong T-values, or 0 for a track
/// without errors. The counter "speed" is 1 for the speed of a player.
void BM_DecodeDigitalTrack(benchmark::State& state) {
    test::EfmWriter writer;
    std::array<u8, 2352> data{};
    std::minstd_rand random(1);
    for (u8& value : data) {
        value = static_cast<u8>(random() >> 8U);
    }
    constexpr u32 kSections = 40;
    for (u32 i = 0; i < kSections; ++i) {
        writer.add_section(data, test::make_q(0, 1, 1, 1, i, 150 + i));
    }
    std::vector<u8>& values = writer.t_values();
    const auto step = static_cast<usize>(state.range(0));
    for (usize i = 100; step > 0 && i + 1 < values.size(); i += step) {
        if (values[i] < 11 && values[i + 1] > 3) {
            ++values[i];
            --values[i + 1];
        }
    }
    u64 bytes = 0;
    for (auto _ : state) {
        DigitalDecoder decoder({}, [&bytes](const DigitalSection& section) { bytes += section.data.size(); });
        decoder.feed(values);
    }
    state.SetBytesProcessed(static_cast<s64>(bytes));
    state.counters["speed"] =
        benchmark::Counter(static_cast<f64>(state.iterations()) * kSections / 75.0, benchmark::Counter::kIsRate);
}
BENCHMARK(BM_DecodeDigitalTrack)->Arg(0)->Arg(400)->Arg(60)->Unit(benchmark::kMillisecond);

/// Measures the read of a biphase code from a video line.
void BM_ReadBiphaseCode(benchmark::State& state) {
    std::vector<f32> line(910);
    for (usize i = 0; i < line.size(); ++i) {
        line[i] = static_cast<f32>(test::biphase_level(0xF80123, static_cast<f64>(i) / 14318181.8));
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(read_biphase_code(line, 14318181.8));
    }
}
BENCHMARK(BM_ReadBiphaseCode);

}  // namespace
}  // namespace dc::analog
