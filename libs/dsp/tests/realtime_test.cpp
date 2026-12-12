// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dsp/dynamics.hpp>
#include <deckcast/dsp/eq.hpp>
#include <deckcast/dsp/fade.hpp>
#include <deckcast/dsp/gain.hpp>
#include <deckcast/dsp/linear_phase.hpp>
#include <deckcast/dsp/loudness.hpp>
#include <deckcast/dsp/meter.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <vector>

#include "test_signals.hpp"

using dc::f32;
using dc::f64;

namespace {

/// Checks that the audio-thread functions of dc_dsp do not allocate.
TEST(DspRealtime, NoAllocationInProcess) {
    constexpr f64 sr = 48000.0;
    auto audio = dc::dsp::test::sine(sr, 440.0, 512, 2);
    dc::dsp::Biquad biquad;
    dc::dsp::ThreeBandEq eq(sr);
    dc::dsp::GainRamp ramp;
    dc::dsp::PeakMeter meter(sr);
    // libebur128 allocates with malloc, which AllocGuard does not count. Its histogram mode does not
    // allocate in add_frames; this check covers the C++ part of process().
    auto loudness = dc::dsp::LoudnessMeter::create(sr, 2);
    ASSERT_TRUE(loudness.ok());
    dc::dsp::Compressor compressor(sr);
    dc::dsp::MultibandCompressor multiband(sr, 2, 128);
    dc::dsp::Limiter limiter(sr, 2);
    dc::dsp::Dither dither(16, dc::dsp::NoiseShaping::lipshitz);
    const std::vector<f32> taps(255, 0.01F);
    auto convolver = dc::dsp::FirConvolver::create(taps, 256);
    ASSERT_TRUE(convolver.ok());
    std::vector<f32> mono(256, 0.1F);

    const dc::testing::AllocGuard guard;
    for (int i = 0; i < 8; ++i) {
        biquad.set(dc::dsp::make_biquad(dc::dsp::BiquadType::lowpass, sr, 2000.0, 0.7));
        biquad.process(audio, 2);
        eq.set_gains(-3.0, 1.0, 2.0);
        eq.process(audio, 2);
        ramp.set_target(i % 2 == 0 ? 0.5F : 1.0F);
        ramp.process(audio, 2);
        dc::dsp::apply_gain(audio, dc::dsp::db_to_gain(-0.1F));
        const auto [l, r] = dc::dsp::crossfader_gains(0.25F, 0.5F);
        dc::dsp::apply_gain(audio, l * r + dc::dsp::fade_in_gain(dc::dsp::FadeCurve::s_curve, 0.5F));
        meter.process(audio, 2);
        loudness.value().process(audio);
        static_cast<void>(loudness.value().reading());
        static_cast<void>(dc::dsp::peak(audio));
        static_cast<void>(dc::dsp::rms(audio));
        compressor.set(dc::dsp::CompressorSettings{});
        compressor.process(audio, 2);
        multiband.set(dc::dsp::MultibandSettings{});
        multiband.process(audio, 2);
        limiter.set(dc::dsp::LimiterSettings{});
        limiter.process(audio);
        dither.process(audio, 2);
        convolver.value().process(mono);
    }
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
