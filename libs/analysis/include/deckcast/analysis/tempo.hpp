// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Tempo (BPM) detection, beat tracking and the beat grid.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace dc::analysis {

/// A beat grid with a constant tempo: the beats are at first_beat_s + n × 60 / bpm.
struct BeatGrid {
    double bpm{0.0};           ///< Beats per minute.
    double first_beat_s{0.0};  ///< The time of the first beat at or after the start, in seconds.

    /// Gives the length of one beat in seconds, or 0 without a tempo.
    [[nodiscard]] double beat_length_s() const noexcept { return bpm > 0.0 ? 60.0 / bpm : 0.0; }

    /// Gives the time of beat n in seconds. Beat 0 is the first beat; n can be negative.
    [[nodiscard]] double beat_time_s(std::int64_t n) const noexcept {
        return first_beat_s + static_cast<double>(n) * beat_length_s();
    }

    /// Gives the beat position of a time: 0.0 at the first beat, 1.0 at the next beat.
    [[nodiscard]] double beat_at(double time_s) const noexcept {
        return bpm > 0.0 ? (time_s - first_beat_s) / beat_length_s() : 0.0;
    }

    /// Gives the time of the beat nearest to a time, in seconds.
    [[nodiscard]] double nearest_beat_s(double time_s) const noexcept {
        return beat_time_s(static_cast<std::int64_t>(std::llround(beat_at(time_s))));
    }
};

/// The settings of a TempoAnalyzer.
///
/// The default range is one octave (87.5 to 175 BPM), so each tempo has one result: 85 BPM becomes
/// 170 BPM. Set the range for the genre, for example 60 to 120 for slow music. The highest tempo
/// must be at least two times the lowest; a smaller range is made larger.
struct TempoOptions {
    double min_bpm{87.5};      ///< The lowest tempo to give. A tempo below it is doubled.
    double max_bpm{175.0};     ///< The highest tempo to give. A tempo above it is halved.
    bool snap_to_whole{true};  ///< Use the nearest whole BPM when the tempo is less than 0.05 BPM from it.
};

/// The result of a tempo analysis.
struct TempoEstimate {
    BeatGrid grid;              ///< The constant-tempo grid that fits the beats best.
    double confidence{0.0};     ///< From 0 to 1: how strongly the audio repeats at the tempo.
    std::vector<double> beats;  ///< The beat times that the beat tracker found, in seconds.
};

/// Finds the tempo and the beats of audio that comes in blocks. It keeps an onset envelope of
/// 100 values each second, then finds the tempo with autocorrelation and the beats with dynamic
/// programming. Not real-time safe.
class TempoAnalyzer {
public:
    /// Makes an analyser for interleaved audio.
    TempoAnalyzer(double sample_rate, std::size_t channels, const TempoOptions& options = {});

    /// Releases the analyser.
    ~TempoAnalyzer();

    /// Moves an analyser.
    TempoAnalyzer(TempoAnalyzer&& other) noexcept;

    /// Moves an analyser into this one.
    TempoAnalyzer& operator=(TempoAnalyzer&& other) noexcept;

    TempoAnalyzer(const TempoAnalyzer&) = delete;
    TempoAnalyzer& operator=(const TempoAnalyzer&) = delete;

    /// Adds interleaved audio. A partial frame at the end is ignored.
    void add(std::span<const float> interleaved);

    /// Gives the tempo and the beats. It gives no value for audio shorter than approximately
    /// 4 seconds, or audio without onsets (for example silence).
    [[nodiscard]] std::optional<TempoEstimate> finish();

private:
    struct State;
    std::unique_ptr<State> s_;
};

/// Fits a constant-tempo grid to beat times, with linear regression. period_s is the approximate
/// beat length: it gives each beat its index, so missing beats do not change the result. It gives
/// no value for fewer than two beats or a period that is not more than 0.
[[nodiscard]] std::optional<BeatGrid> fit_grid(std::span<const double> beats_s, double period_s,
                                               bool snap_to_whole = true);

}  // namespace dc::analysis
