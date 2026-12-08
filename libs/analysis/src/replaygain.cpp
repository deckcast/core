// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/replaygain.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace dc::analysis {

namespace {

/// Formats a value with a fixed count of decimals, with a '.' as the decimal point. With
/// plus_sign, a value that is not negative starts with '+'.
std::string format_fixed(double value, int decimals, bool plus_sign) {
    const double scale = std::pow(10.0, decimals);
    const auto scaled = static_cast<std::int64_t>(std::llround(std::fabs(value) * scale));
    const auto factor = static_cast<std::int64_t>(scale);
    std::string text;
    if (value < 0.0 && scaled != 0) {
        text += '-';
    } else if (plus_sign) {
        text += '+';
    }
    text += std::to_string(scaled / factor);
    if (decimals > 0) {
        std::string fraction = std::to_string(scaled % factor);
        text += '.';
        text.append(static_cast<std::size_t>(decimals) - fraction.size(), '0');
        text += fraction;
    }
    return text;
}

}  // namespace

/// Gives the gain to the reference level, or no value for silence.
std::optional<double> replaygain_of(double integrated_lufs) noexcept {
    if (!std::isfinite(integrated_lufs)) {
        return std::nullopt;
    }
    return replaygain_reference_lufs - integrated_lufs;
}

/// Gives the track gain and peak from a meter.
std::optional<ReplayGain> track_replaygain(const dsp::LoudnessMeter& meter) {
    const auto gain = replaygain_of(meter.integrated_lufs());
    if (!gain) {
        return std::nullopt;
    }
    return ReplayGain{*gain, meter.true_peak()};
}

/// Gives the album gain and peak from the meters of all tracks.
Result<std::optional<ReplayGain>> album_replaygain(std::span<const dsp::LoudnessMeter* const> tracks) {
    auto loudness = dsp::LoudnessMeter::integrated_lufs(tracks);
    if (!loudness) {
        return loudness.error();
    }
    const auto gain = replaygain_of(loudness.value());
    if (!gain) {
        return std::optional<ReplayGain>{};
    }
    double peak = 0.0;
    for (const dsp::LoudnessMeter* track : tracks) {
        peak = std::max(peak, track->true_peak());
    }
    return std::optional<ReplayGain>{ReplayGain{*gain, peak}};
}

/// Formats a gain for a tag.
std::string format_replaygain_gain(double gain_db) {
    return format_fixed(gain_db, 2, true) + " dB";
}

/// Formats a peak for a tag.
std::string format_replaygain_peak(double peak) {
    return format_fixed(peak, 6, false);
}

}  // namespace dc::analysis
