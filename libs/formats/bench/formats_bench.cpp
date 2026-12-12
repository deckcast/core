// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/wav.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <cstdint>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s64;
using dc::usize;

namespace {

/// Makes ten seconds of stereo audio at 44.1 kHz.
dc::formats::PcmAudio make_audio() {
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(441000 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = 0.5F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.013));
    }
    return audio;
}

/// Measures the conversion of float samples to 24-bit integers and back.
void BM_FloatIntRoundTrip(benchmark::State& state) {
    const auto audio = make_audio();
    std::vector<f32> out(audio.samples.size());
    for (auto _ : state) {
        for (usize i = 0; i < audio.samples.size(); ++i) {
            out[i] = dc::formats::int_to_float(dc::formats::float_to_int(audio.samples[i], 24), 24);
        }
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(audio.samples.size()));
}
BENCHMARK(BM_FloatIntRoundTrip);

/// Measures the encoding of ten seconds of audio to WAV. The argument is the bits per sample.
void BM_EncodeWav(benchmark::State& state) {
    const auto audio = make_audio();
    const auto format = state.range(0) == 16 ? dc::formats::SampleFormat::int16 : dc::formats::SampleFormat::int24;
    s64 bytes = 0;
    for (auto _ : state) {
        auto encoded = dc::formats::encode_wav(audio, format);
        bytes = static_cast<s64>(encoded.value().size());
        benchmark::DoNotOptimize(encoded);
    }
    state.SetBytesProcessed(state.iterations() * bytes);
}
BENCHMARK(BM_EncodeWav)->Arg(16)->Arg(24);

/// Measures the decoding of ten seconds of WAV audio. The argument is the bits per sample.
void BM_DecodeWav(benchmark::State& state) {
    const auto format = state.range(0) == 16 ? dc::formats::SampleFormat::int16 : dc::formats::SampleFormat::int24;
    const auto encoded = dc::formats::encode_wav(make_audio(), format).value();
    for (auto _ : state) {
        auto decoded = dc::formats::decode_wav(encoded);
        benchmark::DoNotOptimize(decoded);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(encoded.size()));
}
BENCHMARK(BM_DecodeWav)->Arg(16)->Arg(24);

/// Makes ten seconds of stereo DSD64.
dc::formats::DsdAudio make_dsd() {
    dc::formats::DsdAudio audio;
    audio.samples = static_cast<dc::u64>(dc::formats::kDsd64Rate) * 10;
    for (int c = 0; c < 2; ++c) {
        std::vector<dc::u8> bytes(static_cast<usize>(audio.samples / 8));
        for (usize i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<dc::u8>((i * 0x9DU + static_cast<unsigned>(c)) ^ 0x69U);
        }
        audio.channels.push_back(std::move(bytes));
    }
    return audio;
}

/// Measures the encoding of ten seconds of stereo DSD64. The argument is 0 for DSF and 1 for DSDIFF.
void BM_EncodeDsd(benchmark::State& state) {
    const auto audio = make_dsd();
    s64 bytes = 0;
    for (auto _ : state) {
        auto encoded = state.range(0) == 0 ? dc::formats::encode_dsf(audio) : dc::formats::encode_dsdiff(audio);
        bytes = static_cast<s64>(encoded.value().size());
        benchmark::DoNotOptimize(encoded);
    }
    state.SetBytesProcessed(state.iterations() * bytes);
}
BENCHMARK(BM_EncodeDsd)->Arg(0)->Arg(1);

/// Measures the decoding of ten seconds of stereo DSD64. The argument is 0 for DSF and 1 for DSDIFF.
void BM_DecodeDsd(benchmark::State& state) {
    const auto audio = make_dsd();
    const auto encoded =
        (state.range(0) == 0 ? dc::formats::encode_dsf(audio) : dc::formats::encode_dsdiff(audio)).value();
    for (auto _ : state) {
        auto decoded = state.range(0) == 0 ? dc::formats::decode_dsf(encoded) : dc::formats::decode_dsdiff(encoded);
        benchmark::DoNotOptimize(decoded);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(encoded.size()));
}
BENCHMARK(BM_DecodeDsd)->Arg(0)->Arg(1);

}  // namespace
