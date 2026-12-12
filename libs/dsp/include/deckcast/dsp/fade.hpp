// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Fade curves and crossfader gains. All functions are real-time safe.
/// Products set the curve and the contour. Core does not choose defaults for them.

#include <deckcast/base/types.hpp>

#include <utility>

namespace dc::dsp {

/// The shape of a fade.
enum class FadeCurve {
    linear,       ///< The gain moves in a straight line. The level dips at the middle of a crossfade.
    equal_power,  ///< Sine and cosine gains. The total power stays constant during a crossfade.
    logarithmic,  ///< The level in decibels moves in a straight line, from -60 dB to 0 dB.
    s_curve,      ///< Slow at the two ends and fast in the middle.
};

/// Gives the gain of a fade-in at position t, from 0 (start) to 1 (end). t is clamped to [0, 1].
[[nodiscard]] f32 fade_in_gain(FadeCurve curve, f32 t) noexcept;

/// Gives the gain of a fade-out at position t, from 0 (start) to 1 (end). t is clamped to [0, 1].
[[nodiscard]] f32 fade_out_gain(FadeCurve curve, f32 t) noexcept;

/// Gives the gains (outgoing, incoming) of a crossfade at position t, from 0 to 1.
[[nodiscard]] std::pair<f32, f32> crossfade_gains(FadeCurve curve, f32 t) noexcept;

/// Gives the gains (left side, right side) of a DJ crossfader at position x, from -1 (left) to 1 (right).
/// The contour goes from 0 (smooth: equal power over the full travel) to 1 (sharp: a cut at the edges,
/// for scratching). x and contour are clamped to their ranges.
[[nodiscard]] std::pair<f32, f32> crossfader_gains(f32 x, f32 contour) noexcept;

}  // namespace dc::dsp
