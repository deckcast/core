// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small helpers that more than one effect uses. All are real-time safe.

#include <deckcast/base/types.hpp>

#include <cmath>
#include <numbers>

namespace dc::fx::detail {

/// Gives the coefficient of a one-pole filter with a cutoff frequency.
inline f64 one_pole(f64 sample_rate, f64 cutoff_hz) noexcept {
    return 1.0 - std::exp(-2.0 * std::numbers::pi * cutoff_hz / sample_rate);
}

/// Limits a feedback sample softly above full scale, so that a loop cannot grow without limit.
/// Below full scale the sample is not changed.
inline f64 soft_limit(f64 x) noexcept {
    const f64 a = std::abs(x);
    return a <= 1.0 ? x : std::copysign(1.0 + std::tanh(a - 1.0), x);
}

/// Gives the fractional part of a value, from 0 to just below 1.
inline f64 wrap01(f64 x) noexcept {
    return x - std::floor(x);
}

/// Gives a raised-cosine LFO value from 0 to 1 for a phase from 0 to 1. Phase 0 gives 0.
inline f64 lfo_shape(f64 phase) noexcept {
    return 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * phase);
}

}  // namespace dc::fx::detail
