// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// ReplayGain 2.0: track gain and album gain from EBU R128 loudness.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/loudness.hpp>

#include <optional>
#include <span>
#include <string>

namespace dc::analysis {

/// The ReplayGain 2.0 reference level, in LUFS. A gain moves the audio to this level.
inline constexpr f64 replaygain_reference_lufs = -18.0;

/// A ReplayGain value pair, as the tags store it.
struct ReplayGain {
    f64 gain_db{0.0};  ///< The gain that moves the audio to the reference level, in dB.
    f64 peak{0.0};     ///< The largest peak, linear (1.0 is full scale). It can be above 1.0.
};

/// Gives the gain that moves audio of a loudness to the reference level. It gives no value for
/// silence (a loudness that is not finite).
[[nodiscard]] std::optional<f64> replaygain_of(f64 integrated_lufs) noexcept;

/// Gives the track gain and peak from a meter. The peak is the true peak when the meter measures
/// it, otherwise the sample peak. It gives no value for silence.
[[nodiscard]] std::optional<ReplayGain> track_replaygain(const dsp::LoudnessMeter& meter);

/// Gives the album gain and peak from the meters of all tracks of an album. The gain comes from
/// the loudness of all tracks together, not from the mean of the track gains. The peak is the
/// largest track peak. It fails when the meters do not use the same options or a pointer is null.
/// It gives no value when all tracks are silent.
[[nodiscard]] Result<std::optional<ReplayGain>> album_replaygain(std::span<const dsp::LoudnessMeter* const> tracks);

/// Formats a gain for a tag, for example "-6.52 dB" or "+1.30 dB". The text does not depend on
/// the locale.
[[nodiscard]] std::string format_replaygain_gain(f64 gain_db);

/// Formats a peak for a tag with six decimals, for example "0.988525". The text does not depend
/// on the locale.
[[nodiscard]] std::string format_replaygain_peak(f64 peak);

}  // namespace dc::analysis
