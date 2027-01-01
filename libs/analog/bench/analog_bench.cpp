// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/colour.hpp>
#include <deckcast/analog/disc_codes.hpp>
#include <deckcast/analog/efm.hpp>
#include <deckcast/analog/rf_decode.hpp>
#include <deckcast/base/cpu.hpp>

#include <benchmark/benchmark.h>

#include <memory>
#include <span>
#include <vector>

#include "analog_test_util.hpp"
#include "rf/bit_detector.hpp"
#include "rf/field_finder.hpp"
#include "rf/field_renderer.hpp"
#include "rf/kernels.hpp"
#include "rf/rf_demodulator.hpp"
#include "rf_test_util.hpp"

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

/// Gives a capture of 0.1 s with a digital track.
const std::vector<f32>& capture_samples() {
    static const std::vector<f32> samples = [] {
        test::EfmWriter writer;
        std::array<u8, 2352> data{};
        for (u32 i = 0; i < 9; ++i) {
            writer.add_section(data, test::make_q(0, 1, 1, 1, i, 150 + i));
        }
        test::RfOptions options;
        options.seconds = 0.1;
        options.digital = writer.t_values();
        options.picture = [](f64, f64 x) { return 0.8 * x; };
        return test::make_disc_capture(options);
    }();
    return samples;
}

/// Gives a VHS capture of 0.1 s.
const std::vector<f32>& tape_samples() {
    static const std::vector<f32> samples = [] {
        test::TapeOptions options;
        options.seconds = 0.1;
        options.picture = [](f64, f64 x) { return 0.8 * x; };
        options.colour = [](f64 row, f64) { return std::polar(0.2, row / 30.0); };
        return test::make_tape_capture(options);
    }();
    return samples;
}

/// Gives the generated capture of a medium.
const std::vector<f32>& samples_of(RfMedium medium) {
    return medium == RfMedium::laserdisc ? capture_samples() : tape_samples();
}

/// Measures the demodulation of 64 blocks (11 ms of a capture) with one thread. The counter "speed" is 1 for the speed
/// of a player.
void BM_Demodulate(benchmark::State& state, RfMedium medium) {
    using detail::BlockShape;
    constexpr usize kNet = 64 * BlockShape::net;
    const std::span<const f32> samples = std::span(samples_of(medium)).first(kNet + 2 * BlockShape::guard);
    const auto demodulator = detail::RfDemodulator::create();
    const detail::RfFilters filters(*detail::find_standard(medium, VideoSystem::ntsc), test::kRfRate, 0.1);
    detail::RfChunk chunk;
    for (auto _ : state) {
        demodulator.value()->run(samples, 0, filters, chunk);
        benchmark::DoNotOptimize(chunk.video.data());
    }
    state.counters["speed"] =
        benchmark::Counter(static_cast<f64>(state.iterations()) * kNet / test::kRfRate, benchmark::Counter::kIsRate);
}
BENCHMARK_CAPTURE(BM_Demodulate, Disc, RfMedium::laserdisc)->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(BM_Demodulate, Tape, RfMedium::vhs)->Unit(benchmark::kMillisecond);

/// Measures one field of a tape after the demodulation: the lines, the luma and the colour.
void BM_RenderTapeField(benchmark::State& state) {
    using detail::BlockShape;
    constexpr usize kNet = 64 * BlockShape::net;
    constexpr f64 kVideoRate = test::kRfRate / static_cast<f64>(BlockShape::video_step);
    const detail::RfStandard& standard = *detail::find_standard(RfMedium::vhs, VideoSystem::ntsc);
    const auto demodulator = detail::RfDemodulator::create();
    const detail::RfFilters filters(standard, test::kRfRate, 0.0);
    detail::FieldFinder finder(standard, kVideoRate);
    detail::ChunkWindow window;
    std::vector<detail::FieldPlan> plans;
    const std::span<const f32> samples = tape_samples();
    for (usize at = 0; at + kNet + 2 * BlockShape::guard <= samples.size(); at += kNet) {
        auto chunk = std::make_shared<detail::RfChunk>();
        demodulator.value()->run(samples.subspan(at, kNet + 2 * BlockShape::guard), at, filters, *chunk);
        finder.push(*chunk, plans);
        window.chunks.push_back(std::move(chunk));
    }
    if (plans.empty()) {
        state.SkipWithError("The capture has no field");
        return;
    }
    const auto renderer = detail::FieldRenderer::create(standard, kVideoRate);
    detail::RenderedField field;
    for (auto _ : state) {
        renderer->run(plans.front(), window, field);
        benchmark::DoNotOptimize(field.colour.data());
    }
    state.counters["speed"] =
        benchmark::Counter(static_cast<f64>(state.iterations()) / 59.94, benchmark::Counter::kIsRate);
}
BENCHMARK(BM_RenderTapeField)->Unit(benchmark::kMillisecond);

/// Measures the angles of a block for each version of the kernels. The argument is the CpuLevel.
void BM_PhaseSteps(benchmark::State& state) {
    const auto level = static_cast<CpuLevel>(state.range(0));
    if (level > cpu_level()) {
        state.SkipWithMessage("The processor does not have these instructions");
        return;
    }
    const std::vector<f32> in(2 * 4096, 0.7F);
    const std::array<f32, 2> turn{1.0F, 0.0F};
    std::vector<f32> out(4096);
    for (auto _ : state) {
        detail::kernels(level).phase_steps(in.data(), turn.data(), 1.0F, out.data(), out.size());
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * 4096);
}
BENCHMARK(BM_PhaseSteps)->Arg(0)->Arg(1)->Arg(2);

/// Measures the search for the bits of the digital track.
void BM_DetectBits(benchmark::State& state) {
    std::vector<f32> samples;
    std::minstd_rand random(2);
    for (f32 level = 1.0F; samples.size() < 100'000; level = -level) {
        samples.insert(samples.end(), 3 + random() % 9, level + static_cast<f32>(random() % 100) * 0.004F - 0.2F);
    }
    detail::BitDetector detector;
    for (auto _ : state) {
        for (const f32 sample : samples) {
            if (detector.push(sample)) {
                benchmark::DoNotOptimize(detector.bits());
            }
        }
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(samples.size()));
}
BENCHMARK(BM_DetectBits)->Unit(benchmark::kMicrosecond);

/// Measures the full decode of 0.1 s, with the short tests before it. The argument is the number of threads.
void BM_Decode(benchmark::State& state, RfMedium medium) {
    const test::ScratchFolder folder;
    test::write_rf_file(folder / "rf.s16", samples_of(medium));
    const auto source = open_rf_source(folder / "rf.s16");
    RfDecodeOptions options;
    options.threads = static_cast<usize>(state.range(0));
    options.overwrite = true;
    f64 seconds = 0.0;
    for (auto _ : state) {
        const auto report = RfDecode(*source.value(), folder / "rf", options).run();
        if (!report) {
            state.SkipWithError(report.error().message.c_str());
            break;
        }
        seconds += report.value().seconds;
    }
    state.counters["speed"] = benchmark::Counter(seconds, benchmark::Counter::kIsRate);
}
BENCHMARK_CAPTURE(BM_Decode, Disc, RfMedium::laserdisc)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond)->UseRealTime();
BENCHMARK_CAPTURE(BM_Decode, Tape, RfMedium::vhs)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond)->UseRealTime();

}  // namespace
}  // namespace dc::analog
