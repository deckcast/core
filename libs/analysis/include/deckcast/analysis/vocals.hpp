// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Vocal activity: how much singing or rapping there is at each time of a track, from 0 to 1.
/// The loop suggestions use it to find loops without vocals. The curve comes from one of two
/// sources:
///
/// - VocalAnalyzer finds vocals in the mix, with a pitch tracker (no stems necessary).
/// - vocal_activity_from_stem() measures the level of a vocal stem from a stem separator. This
///   result is more accurate, and the player can also remove the vocals from a loop.

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace dc::analysis {

/// The vocal activity of a track: values from 0 (no vocals) to 1 (vocals), at a fixed rate.
struct VocalActivity {
    double values_per_second{0.0};  ///< The count of values for each second.
    std::vector<float> values;      ///< The values, in time order. Value 0 starts at time 0.

    /// Gives the length of the curve in seconds.
    [[nodiscard]] double duration_s() const noexcept {
        return values_per_second > 0.0 ? static_cast<double>(values.size()) / values_per_second : 0.0;
    }
};

/// Gives a high value of the vocal activity in a time range: the value that 90 % of the values in
/// the range are not more than. Thus one short sound does not count, but a sung phrase does.
/// Gives 0 for an empty range or a range outside the curve.
[[nodiscard]] float vocal_level(const VocalActivity& activity, double from_s, double to_s);

/// The settings of a VocalAnalyzer.
struct VocalOptions {
    double min_f0_hz{100.0};     ///< The lowest voice pitch to look for.
    double max_f0_hz{900.0};     ///< The highest voice pitch to look for.
    double silence_dbfs{-50.0};  ///< Frames below this RMS level have no vocals.
    double smoothing_s{0.3};     ///< The length of the moving mean on the result.
};

/// Finds vocals in a mix that comes in blocks of interleaved audio. Not real-time safe.
///
/// A voice has two properties that most instruments do not have together: a clear pitch
/// (harmonic partials) and a pitch that moves all the time (vibrato, slides and the small
/// changes of a human voice). The analyser uses frames of about 85 ms, with a new frame each
/// 21 ms, in four steps:
///
/// 1. It removes the held sounds: each frequency bin keeps only the part of its magnitude above
///    the lowest magnitude of the bin in the last 0.5 s. A pad or a long synth note goes away. A
///    voice moves its pitch, so most of it stays.
/// 2. It finds the strongest pitch from 100 to 900 Hz with a harmonic sum, and how much it stands
///    out from the other pitches (the harmonicity). Drums and noise have no clear pitch.
/// 3. In a window of about 0.4 s, most frames must have a pitch that is near the pitch of the
///    frame before. Drum hits and noise have a pitch that jumps.
/// 4. It measures how much the pitch moves in the window. A bass note and a held note do not move.
///
/// A lead instrument that bends its notes (a saxophone, a guitar with vibrato) can also get a high
/// value. When a stem separator is available, use vocal_activity_from_stem().
class VocalAnalyzer {
public:
    /// Makes an analyser for interleaved audio.
    VocalAnalyzer(double sample_rate, std::size_t channels, const VocalOptions& options = {});

    /// Releases the analyser.
    ~VocalAnalyzer();

    /// Moves an analyser.
    VocalAnalyzer(VocalAnalyzer&& other) noexcept;

    /// Moves an analyser into this one.
    VocalAnalyzer& operator=(VocalAnalyzer&& other) noexcept;

    VocalAnalyzer(const VocalAnalyzer&) = delete;
    VocalAnalyzer& operator=(const VocalAnalyzer&) = delete;

    /// Adds interleaved audio. A partial frame at the end is ignored.
    void add(std::span<const float> interleaved);

    /// Gives the vocal activity and starts again.
    [[nodiscard]] VocalActivity finish();

private:
    struct State;
    std::unique_ptr<State> s_;
};

/// Gives the vocal activity from a vocal stem (interleaved audio of the vocals only), at 50
/// values each second. An RMS level of -45 dBFS or less gives 0 and -30 dBFS or more gives 1.
[[nodiscard]] VocalActivity vocal_activity_from_stem(std::span<const float> interleaved, double sample_rate,
                                                     std::size_t channels);

}  // namespace dc::analysis
