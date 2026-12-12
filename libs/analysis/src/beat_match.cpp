// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/beat_match.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace dc::analysis {

namespace {

/// Moves a phase into the range -span/2 to +span/2.
f64 wrap(f64 value, f64 span) noexcept {
    return value - span * std::round(value / span);
}

}  // namespace

/// Gives the rate and the beat ratio that need the smallest rate change.
std::optional<TempoMatch> match_tempo(f64 leader_bpm, f64 follower_bpm, const TempoMatchOptions& options) {
    if (!(leader_bpm > 0.0) || !(follower_bpm > 0.0)) {
        return std::nullopt;
    }
    constexpr std::array<f64, 3> ratios{1.0, 0.5, 2.0};
    const usize count = options.allow_half_double ? ratios.size() : 1;
    TempoMatch best;
    f64 best_change = HUGE_VAL;
    for (usize i = 0; i < count; ++i) {
        const f64 rate = leader_bpm / (follower_bpm * ratios[i]);
        const f64 change = std::fabs(std::log(rate));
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
std::optional<PhaseAlignment> align_phase(const BeatGrid& leader, f64 leader_position_s, const BeatGrid& follower,
                                          f64 follower_position_s, f64 beat_ratio, f64 span_beats) {
    if (!(leader.bpm > 0.0) || !(follower.bpm > 0.0) || !(beat_ratio > 0.0)) {
        return std::nullopt;
    }
    const f64 span = span_beats > 0.0 ? span_beats : 1.0;
    const f64 leader_beat = leader.beat_at(leader_position_s);
    const f64 follower_beat = follower.beat_at(follower_position_s) * beat_ratio;
    PhaseAlignment result;
    result.error_beats = wrap(leader_beat - follower_beat, span);
    result.seek_s = result.error_beats / beat_ratio * follower.beat_length_s();
    return result;
}

/// Gives a grid that starts on a downbeat.
BeatGrid bar_grid(const BeatGrid& grid, s64 downbeat) noexcept {
    return BeatGrid{grid.bpm, grid.beat_time_s(downbeat)};
}

/// Gives a loop that starts on the nearest beat.
std::optional<BeatLoop> beat_loop(const BeatGrid& grid, f64 at_s, f64 beats) noexcept {
    if (!(grid.bpm > 0.0) || !(beats > 0.0)) {
        return std::nullopt;
    }
    const f64 start = grid.nearest_beat_s(at_s);
    return BeatLoop{start, start + beats * grid.beat_length_s()};
}

/// Gives the rate for the next block: the base rate with a proportional and an integral correction.
f64 PhaseLock::update(f64 leader_beat, f64 follower_beat, f64 leader_beat_s, f64 block_s) noexcept {
    const f64 span = options_.span_beats > 0.0 ? options_.span_beats : 1.0;
    const f64 error = wrap(leader_beat - follower_beat * beat_ratio_, span);
    last_error_beats_ = error;
    const f64 error_s = error * leader_beat_s;
    const f64 response = options_.response_s > 1e-3 ? options_.response_s : 1e-3;
    const f64 limit = options_.max_nudge;
    f64 correction = 0.0;
    if (std::fabs(error_s) >= options_.deadband_s) {
        correction = error_s / response;
        drift_ = std::clamp(drift_ + options_.drift_gain * correction * block_s / response, -limit, limit);
    }
    const f64 total = std::clamp(correction + drift_, -limit, limit);
    return base_rate_ * (1.0 + total);
}

}  // namespace dc::analysis
