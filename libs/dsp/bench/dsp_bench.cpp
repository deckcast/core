// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/denormal.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dsd_edit.hpp>
#include <deckcast/dsp/dynamics.hpp>
#include <deckcast/dsp/eq.hpp>
#include <deckcast/dsp/fft.hpp>
#include <deckcast/dsp/gain.hpp>
#include <deckcast/dsp/hdcd.hpp>
#include <deckcast/dsp/linear_phase.hpp>
#include <deckcast/dsp/loudness.hpp>
#include <deckcast/dsp/meter.hpp>
#include <deckcast/dsp/processor.hpp>
#include <deckcast/dsp/stretch_delay.hpp>

#include <deckcast/dsp/dst.hpp>
#include <deckcast/dsp/dst_encoder.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <fstream>
#include <iterator>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

constexpr f64 rate = 48000.0;

/// Makes interleaved stereo noise-like audio of the given frame count.
std::vector<f32> make_audio(usize frames) {
    std::vector<f32> audio(frames * 2);
    for (usize i = 0; i < audio.size(); ++i) {
        audio[i] = 0.5F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.731));
    }
    return audio;
}

/// Gives the frame count from the benchmark argument.
usize frames_of(const benchmark::State& state) {
    return static_cast<usize>(state.range(0));
}

/// Records the throughput in frames per second.
void set_frames(benchmark::State& state) {
    state.SetItemsProcessed(state.iterations() * state.range(0));
}

/// Measures one stereo low-pass biquad.
void BM_Biquad(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    dc::dsp::Biquad filter;
    filter.set(dc::dsp::make_biquad(dc::dsp::BiquadType::lowpass, rate, 2000.0, 0.707));
    for (auto _ : state) {
        filter.process(audio, 2);
        benchmark::ClobberMemory();
    }
    set_frames(state);
}
BENCHMARK(BM_Biquad)->Arg(64)->Arg(256)->Arg(1024);

/// Measures the three-band equaliser on stereo audio.
void BM_ThreeBandEq(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    dc::dsp::ThreeBandEq eq(rate);
    eq.set_gains(-6.0, 2.0, 3.0);
    for (auto _ : state) {
        eq.process(audio, 2);
        benchmark::ClobberMemory();
    }
    set_frames(state);
}
BENCHMARK(BM_ThreeBandEq)->Arg(64)->Arg(256)->Arg(1024);

/// Measures a chain of three stereo biquads that the mastering code runs in blocks of 256 frames, through
/// for_each_block() and process_each(). Compare with three runs of BM_Biquad to see the cost of the helpers.
void BM_ProcessorChain(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    std::array<dc::dsp::Biquad, 3> filters;
    filters[0].set(dc::dsp::make_biquad(dc::dsp::BiquadType::highpass, rate, 30.0, 0.707));
    filters[1].set(dc::dsp::make_biquad(dc::dsp::BiquadType::peaking, rate, 1000.0, 1.0, 2.0));
    filters[2].set(dc::dsp::make_biquad(dc::dsp::BiquadType::lowpass, rate, 18000.0, 0.707));
    for (auto _ : state) {
        dc::dsp::for_each_block(audio, 2, 256, [&](std::span<f32> block) { dc::dsp::process_each(filters, block, 2); });
        benchmark::ClobberMemory();
    }
    set_frames(state);
}
BENCHMARK(BM_ProcessorChain)->Arg(256)->Arg(4096);

/// Measures a gain ramp that moves for the whole block. Each run starts from a fresh copy of the
/// audio, because a gain below 1 on the same buffer again and again makes denormals.
void BM_GainRamp(benchmark::State& state) {
    const auto source = make_audio(frames_of(state));
    auto audio = source;
    dc::dsp::GainRamp ramp(1.0F, frames_of(state));
    bool up = false;
    for (auto _ : state) {
        audio = source;
        ramp.set_target(up ? 1.0F : 0.5F);
        up = !up;
        ramp.process(audio, 2);
        benchmark::ClobberMemory();
    }
    set_frames(state);
}
BENCHMARK(BM_GainRamp)->Arg(64)->Arg(256)->Arg(1024);

/// Measures a gain on audio that faded to silence: the samples are denormals.
/// The argument is 1 when a DenormalGuard flushes them to zero, as on the audio thread.
void BM_GainSilenceTail(benchmark::State& state) {
    std::vector<f32> audio(256 * 2);
    const bool flush = state.range(0) != 0;
    for (auto _ : state) {
        std::optional<dc::dsp::DenormalGuard> guard;
        if (flush) {
            guard.emplace();
        }
        std::fill(audio.begin(), audio.end(), 1e-39F);  // A denormal, as at the end of a fade.
        dc::dsp::apply_gain(audio, 0.5F);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * 256);
}
BENCHMARK(BM_GainSilenceTail)->Arg(0)->Arg(1);

/// Measures the peak meter on stereo audio.
void BM_PeakMeter(benchmark::State& state) {
    const auto audio = make_audio(frames_of(state));
    dc::dsp::PeakMeter meter(rate);
    for (auto _ : state) {
        meter.process(audio, 2);
        benchmark::DoNotOptimize(meter.held_peak(0));
    }
    set_frames(state);
}
BENCHMARK(BM_PeakMeter)->Arg(64)->Arg(256)->Arg(1024);

/// Measures the RMS of a block.
void BM_Rms(benchmark::State& state) {
    const auto audio = make_audio(frames_of(state));
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::dsp::rms(audio));
    }
    set_frames(state);
}
BENCHMARK(BM_Rms)->Arg(256)->Arg(4096);

/// Measures a live stereo loudness meter with true peak and published readings, in blocks of the argument.
void BM_LoudnessMeterLive(benchmark::State& state) {
    const auto audio = make_audio(frames_of(state));
    auto meter = dc::dsp::LoudnessMeter::create(rate, 2);
    for (auto _ : state) {
        meter.value().process(audio);
        benchmark::DoNotOptimize(meter.value().reading());
    }
    set_frames(state);
}
BENCHMARK(BM_LoudnessMeterLive)->Arg(256)->Arg(4096);

/// Measures a stereo loudness meter for file analysis: no published readings, with and without true peak.
void BM_LoudnessMeterAnalysis(benchmark::State& state) {
    const auto audio = make_audio(4096);
    dc::dsp::LoudnessOptions options;
    options.publish_readings = false;
    options.true_peak = state.range(0) != 0;
    auto meter = dc::dsp::LoudnessMeter::create(rate, 2, options);
    for (auto _ : state) {
        meter.value().process(audio);
    }
    state.SetItemsProcessed(state.iterations() * 4096);
}
BENCHMARK(BM_LoudnessMeterAnalysis)->Arg(0)->Arg(1);

/// Measures the magnitudes of a real FFT of the size of the argument.
void BM_RealFftMagnitudes(benchmark::State& state) {
    const auto n = frames_of(state);
    auto fft = dc::dsp::RealFft::create(n);
    const auto input = make_audio(n / 2);
    std::vector<f32> mags(n / 2 + 1);
    for (auto _ : state) {
        fft.value().magnitudes(input, mags);
        benchmark::DoNotOptimize(mags.data());
    }
    set_frames(state);
}
BENCHMARK(BM_RealFftMagnitudes)->Arg(1920)->Arg(8000);

/// Measures an inverse complex FFT. The argument is the size.
void BM_ComplexInverseFft(benchmark::State& state) {
    auto fft = dc::dsp::ComplexInverseFft::create(static_cast<usize>(state.range(0)));
    fft.value().bins()[1] = {1.0F, 0.5F};
    for (auto _ : state) {
        benchmark::DoNotOptimize(fft.value().inverse().data());
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_ComplexInverseFft)->Arg(256)->Arg(4096);

/// Measures a stereo compressor on a block of the size of the argument.
void BM_Compressor(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    dc::dsp::Compressor compressor(rate);
    const auto source = audio;
    for (auto _ : state) {
        std::copy(source.begin(), source.end(), audio.begin());  // Each pass changes the audio in place.
        compressor.process(audio, 2);
        benchmark::DoNotOptimize(audio.data());
    }
    set_frames(state);
}
BENCHMARK(BM_Compressor)->Arg(512);

/// Measures a stereo broadcast delay of 8 s on a block of 512 frames, while the delay is constant (0) or becomes longer
/// (1).
void BM_StretchDelay(benchmark::State& state) {
    constexpr usize longest = 8 * 48000;
    const bool builds = state.range(0) != 0;
    auto audio = make_audio(512);
    dc::dsp::StretchDelay delay(rate, 2, longest);
    usize target = 48000;
    for (auto _ : state) {
        target = builds ? (target + 51) % longest : target;
        delay.set_target(target);
        delay.process(audio, 2);
        benchmark::DoNotOptimize(audio.data());
    }
    state.SetItemsProcessed(state.iterations() * 512);
}
BENCHMARK(BM_StretchDelay)->Arg(0)->Arg(1);

/// Measures a stereo three-band compressor on a block of the size of the argument.
void BM_MultibandCompressor(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    dc::dsp::MultibandCompressor multiband(rate, 2, 512);
    const auto source = audio;
    for (auto _ : state) {
        std::copy(source.begin(), source.end(), audio.begin());  // Each pass changes the audio in place.
        multiband.process(audio, 2);
        benchmark::DoNotOptimize(audio.data());
    }
    set_frames(state);
}
BENCHMARK(BM_MultibandCompressor)->Arg(512);

/// Measures a stereo look-ahead limiter on a block of the size of the argument.
void BM_Limiter(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    dc::dsp::Limiter limiter(rate, 2);
    dc::dsp::LimiterSettings settings;
    settings.input_gain_db = 6.0;
    limiter.set(settings);
    const auto source = audio;
    for (auto _ : state) {
        std::copy(source.begin(), source.end(), audio.begin());  // Each pass changes the audio in place.
        limiter.process(audio);
        benchmark::DoNotOptimize(audio.data());
    }
    set_frames(state);
}
BENCHMARK(BM_Limiter)->Arg(512);

/// Measures 16-bit stereo dither with noise shaping on a block of the size of the argument.
void BM_Dither(benchmark::State& state) {
    auto audio = make_audio(frames_of(state));
    dc::dsp::Dither dither(16, dc::dsp::NoiseShaping::lipshitz);
    const auto source = audio;
    for (auto _ : state) {
        std::copy(source.begin(), source.end(), audio.begin());  // Each pass changes the audio in place.
        dither.process(audio, 2);
        benchmark::DoNotOptimize(audio.data());
    }
    set_frames(state);
}
BENCHMARK(BM_Dither)->Arg(512);

/// Makes a linear-phase filter for a peaking band at 100 Hz, with the tap count of the mastering chain.
std::vector<f32> make_linear_eq() {
    const auto band = dc::dsp::make_biquad(dc::dsp::BiquadType::peaking, rate, 100.0, 1.0, 4.0);
    const auto taps = dc::dsp::design_linear_phase_fir(
        [&band](f64 hz) { return std::pow(10.0, dc::dsp::magnitude_db(band, rate, hz) / 20.0); }, rate,
        dc::dsp::linear_phase_taps_for(rate, 100.0));
    return taps.ok() ? taps.value() : std::vector<f32>{1.0F};
}

/// Measures the design of a linear-phase EQ filter (3841 taps at 48 kHz).
void BM_LinearPhaseDesign(benchmark::State& state) {
    for (auto _ : state) {
        auto taps = make_linear_eq();
        benchmark::DoNotOptimize(taps.data());
    }
}
BENCHMARK(BM_LinearPhaseDesign);

/// Measures the streaming FFT convolver with the linear-phase EQ filter, on one channel.
void BM_FirConvolver(benchmark::State& state) {
    const auto taps = make_linear_eq();
    auto conv = dc::dsp::FirConvolver::create(taps, frames_of(state));
    std::vector<f32> block(frames_of(state), 0.25F);
    for (auto _ : state) {
        conv.value().process(block);
        benchmark::ClobberMemory();
    }
    set_frames(state);
}
BENCHMARK(BM_FirConvolver)->Arg(1024)->Arg(8192);

/// Measures the offline linear-phase filter on one second of stereo audio.
void BM_FilterLinearPhase(benchmark::State& state) {
    const auto taps = make_linear_eq();
    auto audio = make_audio(frames_of(state));
    for (auto _ : state) {
        auto status = dc::dsp::filter_linear_phase(audio, 2, taps);
        benchmark::DoNotOptimize(status);
        benchmark::ClobberMemory();
    }
    set_frames(state);
}
BENCHMARK(BM_FilterLinearPhase)->Arg(48000);

/// Measures DSD to PCM conversion of one second of stereo DSD. The argument is the DSD rate as a multiple of 64 × 44.1
/// kHz: 1 is DSD64 to 44.1 kHz, 4 is DSD256 to 176.4 kHz. Items are DSD bytes of each channel.
void BM_DsdToPcm(benchmark::State& state) {
    const auto m = static_cast<dc::u32>(state.range(0));
    auto conv = dc::dsp::DsdToPcm::make(2'822'400 * m, 44'100 * m, 2).value();
    std::vector<dc::u8> bytes(static_cast<usize>(352'800) * m);
    for (usize i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<dc::u8>((i * 0x9DU) ^ 0x69U);
    }
    const std::span<const dc::u8> both[] = {bytes, bytes};
    std::vector<f32> out;
    out.reserve(static_cast<usize>(44'100) * m * 2 + 64);
    for (auto _ : state) {
        out.clear();
        conv.process(both, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(bytes.size()));
}
BENCHMARK(BM_DsdToPcm)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond);

/// Converts one second of stereo 44.1 kHz PCM to DSD64 (argument 1) or DSD128 (argument 2) with the order-7
/// modulator.
void BM_PcmToDsd(benchmark::State& state) {
    const auto m = static_cast<dc::u32>(state.range(0));
    std::vector<f32> pcm(44'100 * 2);
    for (usize i = 0; i < 44'100; ++i) {
        pcm[i * 2] = static_cast<f32>(0.5 * std::sin(static_cast<f64>(i) * 0.142));
        pcm[i * 2 + 1] = static_cast<f32>(0.5 * std::sin(static_cast<f64>(i) * 0.031));
    }
    auto c = dc::dsp::PcmToDsd::make(44'100, 2'822'400 * m, 2).value();
    std::vector<std::vector<dc::u8>> out(2);
    for (auto _ : state) {
        c.reset();
        out[0].clear();
        out[1].clear();
        c.process(pcm, out);
        c.finish(out);
        benchmark::DoNotOptimize(out[0].data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(out[0].size() * 8));
}
BENCHMARK(BM_PcmToDsd)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// Changes the level of one second (75 frames) in the middle of 2 seconds of stereo DSD64 by -6 dB, with both joins.
void BM_DsdEditGain(benchmark::State& state) {
    std::vector<f32> pcm(88'200 * 2);
    for (usize i = 0; i < 88'200; ++i) {
        pcm[i * 2] = static_cast<f32>(0.5 * std::sin(static_cast<f64>(i) * 0.142));
        pcm[i * 2 + 1] = static_cast<f32>(0.5 * std::sin(static_cast<f64>(i) * 0.031));
    }
    auto c = dc::dsp::PcmToDsd::make(44'100, 2'822'400, 2).value();
    std::vector<std::vector<dc::u8>> dsd(2);
    c.process(pcm, dsd);
    c.finish(dsd);
    for (auto _ : state) {
        auto copy = dsd;
        auto r = dc::dsp::apply_dsd_gain(copy, 2'822'400, dc::dsp::DsdFrameRange{37, 75}, -6.0F);
        benchmark::DoNotOptimize(r);
    }
    state.SetItemsProcessed(state.iterations() * 75);
}
BENCHMARK(BM_DsdEditGain)->Unit(benchmark::kMillisecond);

/// Decodes 10 seconds of stereo HDCD audio at 44.1 kHz with peak extension and -3 dB of gain. The low bits carry a
/// format B code every 0.25 s, scrambled as on a disc, so the decoder does all of its work.
void BM_HdcdDecode(benchmark::State& state) {
    constexpr usize kFrames = 441'000;
    std::vector<dc::u8> bits(kFrames, 0);
    for (usize last = 1000; last < kFrames; last += 11'025) {
        const dc::u64 code = (dc::u64{0x7E0FA006U} << 16U) | (0x16U << 8U) | (0x16U ^ 0xFFU);
        for (usize k = 0; k < 48; ++k) {
            bits[last - 47 + k] = static_cast<dc::u8>((code >> (47 - k)) & 1U);
        }
    }
    std::vector<dc::s16> in(kFrames * 2);
    std::vector<dc::u8> raw(kFrames, 0);
    for (usize i = 0; i < kFrames; ++i) {
        raw[i] = static_cast<dc::u8>(bits[i] ^ (i >= 5 ? raw[i - 5] : 0) ^ (i >= 23 ? raw[i - 23] : 0));
        const auto v = static_cast<dc::s32>(30000.0 * std::sin(static_cast<f64>(i) * 0.0627));
        const auto level = static_cast<dc::u16>(static_cast<dc::s16>(v));
        in[i * 2] = static_cast<dc::s16>((level & 0xFFFEU) | raw[i]);
        in[i * 2 + 1] = in[i * 2];
    }
    std::vector<dc::s32> out(in.size());
    for (auto _ : state) {
        dc::dsp::HdcdDecoder dec(44'100, 2);
        dec.process(in, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kFrames));
}
BENCHMARK(BM_HdcdDecode)->Unit(benchmark::kMillisecond);

/// Encodes a 10-second stereo master at 44.1 kHz to HDCD: loud passages with peak extension and quiet passages with
/// the largest gain step, with dither.
void BM_HdcdEncode(benchmark::State& state) {
    constexpr usize kFrames = 441'000;
    std::vector<f32> master(kFrames * 2);
    for (usize i = 0; i < kFrames; ++i) {
        const f64 amp = (i / 44'100) % 2 == 0 ? 0.95 : 0.01;
        master[i * 2] = static_cast<f32>(amp * std::sin(static_cast<f64>(i) * 0.0627));
        master[i * 2 + 1] = static_cast<f32>(amp * std::sin(static_cast<f64>(i) * 0.0311));
    }
    const dc::dsp::HdcdEncoder enc(44'100, 2);
    for (auto _ : state) {
        auto result = enc.encode(master);
        benchmark::DoNotOptimize(result.samples.data());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<dc::s64>(kFrames));
}
BENCHMARK(BM_HdcdEncode)->Unit(benchmark::kMillisecond);

/// Decodes one DST frame of the test vectors again and again: argument 0 is a stereo 1 kHz sine frame (3153
/// bytes), 1 a five-channel frame (8528 bytes). Real time is 75 frames each second.
void BM_DstDecodeFrame(benchmark::State& state) {
    const bool five = state.range(0) == 1;
    std::ifstream in(
        std::filesystem::path(DC_DST_VECTORS) / (five ? "v08_sine1k_5ch.dst" : "v03_sine1k_2ch_3frames.dst"),
        std::ios::binary);
    std::vector<dc::u8> file{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    file.resize(five ? 8528 : 3153);
    dc::dsp::DstDecoder decoder(five ? 5 : 2);
    std::vector<dc::u8> out(decoder.output_bytes());
    for (auto _ : state) {
        auto ok = decoder.decode(file, out);
        benchmark::DoNotOptimize(ok.ok());
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations());
    state.SetLabel("frames");
}
BENCHMARK(BM_DstDecodeFrame)->Arg(0)->Arg(1);

/// Encodes the DSD of a test vector frame again and again, with the check decode: argument 0 is a stereo 1 kHz sine
/// frame, 1 a five-channel frame. Real time is 75 frames each second.
void BM_DstEncodeFrame(benchmark::State& state) {
    const bool five = state.range(0) == 1;
    const dc::u32 channels = five ? 5 : 2;
    std::ifstream in(
        std::filesystem::path(DC_DST_VECTORS) / (five ? "v08_sine1k_5ch.dsd" : "v03_sine1k_2ch_3frames.dsd"),
        std::ios::binary);
    std::vector<dc::u8> file{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    dc::dsp::DstEncoder encoder(channels);
    file.resize(encoder.input_bytes(), 0x69);
    for (auto _ : state) {
        auto coded = encoder.encode(file);
        benchmark::DoNotOptimize(coded);
    }
    state.SetItemsProcessed(state.iterations());
    state.SetLabel("frames");
}
BENCHMARK(BM_DstEncodeFrame)->Arg(0)->Arg(1);

}  // namespace
