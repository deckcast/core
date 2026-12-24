// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD audio with and without HDCD codes, for the tests and the benchmarks of HDCD on rips.

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/hdcd.hpp>

#include <cmath>
#include <numbers>
#include <vector>

namespace dc::disc_jobs::test {

/// Gives a stereo float master: a 440 Hz and a 554 Hz tone, loud in the first half and 30 dB down in
/// the second half, so that an HDCD encoder uses peak extension and the low-level gain.
inline std::vector<f32> hdcd_master(f64 seconds) {
    const auto frames = static_cast<usize>(seconds * 44100.0);
    std::vector<f32> out(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        const f64 t = static_cast<f64>(i) / 44100.0;
        const f64 level = i < frames / 2 ? 0.95 : 0.03;
        out[2 * i] = static_cast<f32>(level * std::sin(2.0 * std::numbers::pi * 440.0 * t));
        out[2 * i + 1] = static_cast<f32>(level * std::sin(2.0 * std::numbers::pi * 554.37 * t));
    }
    return out;
}

/// Gives the 16-bit little-endian bytes of interleaved samples, as a CD gives them.
inline std::vector<u8> to_bytes(const std::vector<s16>& samples) {
    std::vector<u8> out(samples.size() * 2);
    for (usize i = 0; i < samples.size(); ++i) {
        const auto v = static_cast<u16>(samples[i]);
        out[2 * i] = static_cast<u8>(v & 0xFFU);
        out[2 * i + 1] = static_cast<u8>(v >> 8U);
    }
    return out;
}

/// Gives CD audio bytes with HDCD codes, made with the HDCD encoder of core.
inline std::vector<u8> hdcd_bytes(f64 seconds) {
    const dsp::HdcdEncoder encoder(44100, 2);
    return to_bytes(encoder.encode(hdcd_master(seconds)).samples);
}

/// Gives CD audio bytes of the same master without HDCD codes: the samples rounded to 16 bits.
inline std::vector<u8> plain_bytes(f64 seconds) {
    const auto master = hdcd_master(seconds);
    std::vector<s16> samples(master.size());
    for (usize i = 0; i < master.size(); ++i) {
        samples[i] = static_cast<s16>(std::lround(master[i] * 32767.0F));
    }
    return to_bytes(samples);
}

}  // namespace dc::disc_jobs::test
