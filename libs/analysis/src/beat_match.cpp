// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/beat_match.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace dc::analysis {

namespace {

/// Moves a phase into the range -span/2 to +span/2.
double wrap(double value, double span) noexcept {
    return value - span * std::round(value / span);
}

}  // namespace

/// Gives the rate and the beat ratio that need the smallest rate change.
std::optional<TempoMatch> match_tempo(double leader_bpm, double follower_bpm, const TempoMatchOptions& options) {
    if (!(leader_bpm > 0.0) || !(follower_bpm > 0.0)) {
        return std::nullopt;
    }
    constexpr std::array<double, 3> ratios{1.0, 0.5, 2.0};
    const std::size_t count = options.allow_half_double ? ratios.size() : 1;
    TempoMatch best;
    double best_change = HUGE_VAL;
    for (std::size_t i = 0; i < count; ++i) {
        const double rate = leader_bpm / (follower_bpm * ratios[i]);
        const double change = std::fabs(std::log(rate));
        if (change < best_change - 1e-12) {
            best_change = change;
            best.rate = rate;
            best.beat_ratio = ratios[i];
        }
    }
    best.pitch_percent = (best.rate - 1.0) * 100.0;
    best.in_range = std::fabs(best.pitch_percent) <= options.max_pitch_percent + 1e-9;
    return best;
}

/// Gives the phase error and the shortest seek that removes it.
std::optional<PhaseAlignment> align_phase(const BeatGrid& leader, double leader_position_s, const BeatGrid& follower,
                                          double follower_position_s, double beat_ratio, double span_beats) {
    if (!(leader.bpm > 0.0) || !(follower.bpm > 0.0) || !(beat_ratio > 0.0)) {
        return std::nullopt;
    }
    const double span = span_beats > 0.0 ? span_beats : 1.0;
    const double leader_beat = leader.beat_at(leader_position_s);
    const double follower_beat = follower.beat_at(follower_position_s) * beat_ratio;
    PhaseAlignment result;
    result.error_beats = wrap(leader_beat - follower_beat, span);
    result.seek_s = result.error_beats / beat_ratio * follower.beat_length_s();
    return result;
}

/// Gives a grid that starts on a downbeat.
BeatGrid bar_grid(const BeatGrid& grid, std::int64_t downbeat) noexcept {
    return BeatGrid{grid.bpm, grid.beat_time_s(downbeat)};
}

/// Gives a loop that starts on the nearest beat.
std::optional<BeatLoop> beat_loop(const BeatGrid& grid, double at_s, double beats) noexcept {
    if (!(grid.bpm > 0.0) || !(beats > 0.0)) {
        return std::nullopt;
    }
    const double start = grid.nearest_beat_s(at_s);
    return BeatLoop{start, start + beats * grid.beat_length_s()};
}

/// Gives the rate for the next block: the base rate with a proportional and an integral correction.
double PhaseLock::update(double leader_beat, double follower_beat, double leader_beat_s, double block_s) noexcept {
    const double span = options_.span_beats > 0.0 ? options_.span_beats : 1.0;
    const double error = wrap(leader_beat - follower_beat * beat_ratio_, span);
    last_error_beats_ = error;
    const double error_s = error * leader_beat_s;
    const double response = options_.response_s > 1e-3 ? options_.response_s : 1e-3;
    const double limit = options_.max_nudge;
    double correction = 0.0;
    if (std::fabs(error_s) >= options_.deadband_s) {
        correction = error_s / response;
        drift_ = std::clamp(drift_ + options_.drift_gain * correction * block_s / response, -limit, limit);
    }
    const double total = std::clamp(correction + drift_, -limit, limit);
    return base_rate_ * (1.0 + total);
}

}  // namespace dc::analysis
