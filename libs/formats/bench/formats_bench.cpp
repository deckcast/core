// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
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

}  // namespace
