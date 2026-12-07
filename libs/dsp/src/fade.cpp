// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/fade.hpp>

#include <deckcast/dsp/gain.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dc::dsp {
namespace {

constexpr float half_pi = std::numbers::pi_v<float> / 2.0F;

/// The smallest edge width of a sharp crossfader contour, as a part of the half travel.
constexpr float min_edge = 0.02F;

}  // namespace

/// Gives the gain of a fade-in at position t, from 0 (start) to 1 (end).
float fade_in_gain(FadeCurve curve, float t) noexcept {
    t = std::clamp(t, 0.0F, 1.0F);
    switch (curve) {
        case FadeCurve::linear: return t;
        case FadeCurve::equal_power: return std::sin(t * half_pi);
        case FadeCurve::logarithmic: return t <= 0.0F ? 0.0F : db_to_gain(-60.0F * (1.0F - t));
        case FadeCurve::s_curve: return t * t * (3.0F - 2.0F * t);
    }
    return t;
}

/// Gives the gain of a fade-out at position t, from 0 (start) to 1 (end).
float fade_out_gain(FadeCurve curve, float t) noexcept {
    return fade_in_gain(curve, 1.0F - std::clamp(t, 0.0F, 1.0F));
}

/// Gives the gains (outgoing, incoming) of a crossfade at position t, from 0 to 1.
std::pair<float, float> crossfade_gains(FadeCurve curve, float t) noexcept {
    return {fade_out_gain(curve, t), fade_in_gain(curve, t)};
}

/// Gives the gains (left side, right side) of a DJ crossfader at position x, from -1 to 1.
std::pair<float, float> crossfader_gains(float x, float contour) noexcept {
    x = std::clamp(x, -1.0F, 1.0F);
    contour = std::clamp(contour, 0.0F, 1.0F);
    // Each side reaches full gain once the fader is "edge" away from the far end.
    const float edge = std::max(1.0F - contour, min_edge);
    const float left = std::min(1.0F, (1.0F - x) / 2.0F / edge);
    const float right = std::min(1.0F, (1.0F + x) / 2.0F / edge);
    return {std::sin(left * half_pi), std::sin(right * half_pi)};
}

}  // namespace dc::dsp
