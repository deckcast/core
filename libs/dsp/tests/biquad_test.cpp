// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/biquad.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <span>
#include <vector>

#include "test_signals.hpp"

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::dsp::Biquad;
using dc::dsp::BiquadType;
using dc::dsp::magnitude_db;
using dc::dsp::make_biquad;

constexpr f64 sr = 48000.0;
constexpr f64 butterworth_q = 0.70710678118654752;

/// Checks that the default coefficients pass audio with no change.
TEST(Biquad, DefaultIsIdentity) {
    Biquad f;
    std::vector<f32> audio{0.5F, -0.25F, 1.0F, 0.0F};
    const auto copy = audio;
    f.process(audio, 1);
    EXPECT_EQ(audio, copy);
}

/// Checks a Butterworth low-pass: 0 dB at DC, -3 dB at the corner, strong cut far above it.
TEST(Biquad, LowpassResponse) {
    const auto c = make_biquad(BiquadType::lowpass, sr, 1000.0, butterworth_q);
    EXPECT_NEAR(magnitude_db(c, sr, 1.0), 0.0, 0.01);
    EXPECT_NEAR(magnitude_db(c, sr, 1000.0), -3.01, 0.05);
    EXPECT_LT(magnitude_db(c, sr, 10000.0), -38.0);
}

/// Checks a Butterworth high-pass: -3 dB at the corner and 0 dB far above it.
TEST(Biquad, HighpassResponse) {
    const auto c = make_biquad(BiquadType::highpass, sr, 200.0, butterworth_q);
    EXPECT_NEAR(magnitude_db(c, sr, 200.0), -3.01, 0.05);
    EXPECT_NEAR(magnitude_db(c, sr, 10000.0), 0.0, 0.01);
    EXPECT_LT(magnitude_db(c, sr, 20.0), -38.0);
}

/// Checks that a peaking filter gives its gain at the centre and 0 dB far away.
TEST(Biquad, PeakingResponse) {
    const auto boost = make_biquad(BiquadType::peaking, sr, 1000.0, 1.0, 6.0);
    EXPECT_NEAR(magnitude_db(boost, sr, 1000.0), 6.0, 0.01);
    EXPECT_NEAR(magnitude_db(boost, sr, 20.0), 0.0, 0.1);
    const auto cut = make_biquad(BiquadType::peaking, sr, 1000.0, 1.0, -12.0);
    EXPECT_NEAR(magnitude_db(cut, sr, 1000.0), -12.0, 0.01);
}

/// Checks that the shelf filters give their gain on the shelf side and 0 dB on the other side.
TEST(Biquad, ShelfResponse) {
    const auto low = make_biquad(BiquadType::low_shelf, sr, 100.0, butterworth_q, -9.0);
    EXPECT_NEAR(magnitude_db(low, sr, 5.0), -9.0, 0.05);
    EXPECT_NEAR(magnitude_db(low, sr, 10000.0), 0.0, 0.05);
    const auto high = make_biquad(BiquadType::high_shelf, sr, 8000.0, butterworth_q, 4.0);
    EXPECT_NEAR(magnitude_db(high, sr, 23000.0), 4.0, 0.1);
    EXPECT_NEAR(magnitude_db(high, sr, 50.0), 0.0, 0.05);
}

/// Checks that a notch removes its centre frequency.
TEST(Biquad, NotchRemovesCentre) {
    const auto c = make_biquad(BiquadType::notch, sr, 1000.0, 2.0);
    EXPECT_LT(magnitude_db(c, sr, 1000.0), -60.0);
    EXPECT_NEAR(magnitude_db(c, sr, 100.0), 0.0, 0.1);
}

/// Checks that a band-pass gives 0 dB at its centre (constant peak gain form).
TEST(Biquad, BandpassPeakIsUnity) {
    const auto c = make_biquad(BiquadType::bandpass, sr, 2000.0, 1.0);
    EXPECT_NEAR(magnitude_db(c, sr, 2000.0), 0.0, 0.01);
    EXPECT_LT(magnitude_db(c, sr, 50.0), -20.0);
}

/// Checks that the measured level of filtered sines agrees with magnitude_db.
TEST(Biquad, ProcessMatchesResponse) {
    const auto c = make_biquad(BiquadType::peaking, sr, 1000.0, 1.0, 6.0);
    for (const f64 freq : {200.0, 1000.0, 5000.0}) {
        Biquad f;
        f.set(c);
        auto audio = dc::dsp::test::sine(sr, freq, 48000);
        const f64 in_db = dc::dsp::test::channel_rms_db(audio, 1, 0, 4800);
        f.process(audio, 1);
        const f64 out_db = dc::dsp::test::channel_rms_db(audio, 1, 0, 4800);
        EXPECT_NEAR(out_db - in_db, magnitude_db(c, sr, freq), 0.05) << "at " << freq << " Hz";
    }
}

/// Checks that each channel has its own state.
TEST(Biquad, ChannelsAreIndependent) {
    Biquad f;
    f.set(make_biquad(BiquadType::lowpass, sr, 500.0, butterworth_q));
    auto stereo = dc::dsp::test::sine(sr, 5000.0, 4800, 2);
    for (usize i = 1; i < stereo.size(); i += 2) {
        stereo[i] = 0.0F;
    }
    f.process(stereo, 2);
    for (usize i = 1; i < stereo.size(); i += 2) {
        ASSERT_EQ(stereo[i], 0.0F);
    }
}

/// Checks that reset() clears the state, so the same input gives the same output again.
TEST(Biquad, ResetClearsState) {
    Biquad f;
    f.set(make_biquad(BiquadType::lowpass, sr, 1000.0, butterworth_q));
    auto first = dc::dsp::test::sine(sr, 440.0, 256);
    auto second = first;
    f.process(first, 1);
    f.reset();
    f.process(second, 1);
    EXPECT_EQ(first, second);
}

/// Checks that frequencies out of range are clamped and give finite coefficients.
TEST(Biquad, ClampsInvalidInput) {
    for (const f64 freq : {-10.0, 0.0, 24000.0, 1e9}) {
        const auto c = make_biquad(BiquadType::lowpass, sr, freq, 0.0);
        EXPECT_TRUE(std::isfinite(c.b0) && std::isfinite(c.b1) && std::isfinite(c.b2) && std::isfinite(c.a1) &&
                    std::isfinite(c.a2))
            << "freq " << freq;
    }
}

}  // namespace
