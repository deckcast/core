// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Beat matching: the tempo and the phase of one deck (the follower) to the tempo and the phase of
/// another deck (the leader). The functions give the play rate, the seek that aligns the beats or
/// the bars, and a phase lock that keeps the beats aligned while the two decks play.

#include <deckcast/analysis/tempo.hpp>

#include <cstdint>
#include <optional>

namespace dc::analysis {

/// The settings of match_tempo().
struct TempoMatchOptions {
    double max_pitch_percent{8.0};  ///< The largest rate change, in percent. 8 is the range of most DJ players.
    bool allow_half_double{true};   ///< Also try half and double tempo, for example 87 BPM to 174 BPM.
};

/// How the follower must play to have the tempo of the leader.
struct TempoMatch {
    double rate{1.0};           ///< The play rate of the follower: 1.0 is the normal speed.
    double beat_ratio{1.0};     ///< Leader beats in one follower beat: 0.5, 1 or 2.
    double pitch_percent{0.0};  ///< The rate change in percent: (rate - 1) × 100.
    bool in_range{true};        ///< The rate change is not more than max_pitch_percent.
};

/// Gives the play rate that makes the tempo of the follower the same as the tempo of the leader.
/// It uses the beat ratio (0.5, 1 or 2) that needs the smallest rate change. It gives no value
/// when one tempo is not more than 0.
[[nodiscard]] std::optional<TempoMatch> match_tempo(double leader_bpm, double follower_bpm,
                                                    const TempoMatchOptions& options = {});

/// The seek that aligns the follower with the leader.
struct PhaseAlignment {
    double error_beats{0.0};  ///< The phase error before the seek, in leader beats, from -span/2 to +span/2.
    double seek_s{0.0};       ///< Add this to the follower position, in seconds of the follower track.
};

/// Gives the seek that aligns the beats of the follower with the beats of the leader.
///
/// The two grids must start on a downbeat (see bar_grid()) when span_beats is more than 1.
/// span_beats sets what aligns: 1 aligns beats, 4 aligns bars, 16 aligns 4-bar phrases. A
/// positive error means that the follower is late. The seek is the shortest move that removes the
/// error, so it is never more than half a span. It gives no value for a grid without a tempo or a
/// beat ratio that is not more than 0.
[[nodiscard]] std::optional<PhaseAlignment> align_phase(const BeatGrid& leader, double leader_position_s,
                                                        const BeatGrid& follower, double follower_position_s,
                                                        double beat_ratio = 1.0, double span_beats = 1.0);

/// Gives a grid whose beat 0 is the downbeat with an index in the old grid. The tempo does not
/// change. Use it with the downbeat from find_downbeat().
[[nodiscard]] BeatGrid bar_grid(const BeatGrid& grid, std::int64_t downbeat) noexcept;

/// A loop that starts on a beat.
struct BeatLoop {
    double start_s{0.0};  ///< The start of the loop, in seconds.
    double end_s{0.0};    ///< The end of the loop, in seconds.
};

/// Gives a loop of a number of beats that starts on the beat nearest to a time. Use it for an
/// "auto loop" button. Gives no value for a grid without a tempo or beats that are not more than 0.
[[nodiscard]] std::optional<BeatLoop> beat_loop(const BeatGrid& grid, double at_s, double beats) noexcept;

/// The settings of a PhaseLock.
struct PhaseLockOptions {
    double response_s{2.0};     ///< The time in which the lock removes most of a phase error.
    double max_nudge{0.02};     ///< The largest rate correction: 0.02 is ±2 %.
    double deadband_s{0.0005};  ///< A phase error smaller than this many seconds gets no correction.
    double drift_gain{0.5};     ///< How fast the lock learns a constant tempo error (0 turns it off).
    double span_beats{1.0};     ///< 1 locks beats, 4 locks bars (the grids must start on a downbeat).
};

/// Keeps the beats of a follower aligned with the beats of a leader while they play. It
/// corrects the rate with small changes ("nudges"), as a DJ does with the pitch bend. Call
/// update() once for each audio block. All functions are real-time safe: they do not allocate,
/// lock or throw.
class PhaseLock {
public:
    /// Makes a lock with settings.
    explicit PhaseLock(const PhaseLockOptions& options = {}) noexcept : options_(options) {}

    /// Sets the tempo match: the base rate and the beat ratio from match_tempo().
    void set_match(const TempoMatch& match) noexcept {
        base_rate_ = match.rate;
        beat_ratio_ = match.beat_ratio;
    }

    /// Clears the learned tempo error. Call it after a load or a seek.
    void reset() noexcept {
        drift_ = 0.0;
        last_error_beats_ = 0.0;
    }

    /// Gives the play rate of the follower for the next block.
    ///
    /// leader_beat and follower_beat are the beat positions at the start of the block
    /// (BeatGrid::beat_at()). leader_beat_s is the length of a leader beat at its current rate,
    /// in seconds. block_s is the length of the block, in seconds.
    [[nodiscard]] double update(double leader_beat, double follower_beat, double leader_beat_s,
                                double block_s) noexcept;

    /// Gives the phase error of the last update(), in leader beats. Positive means that the
    /// follower is late.
    [[nodiscard]] double error_beats() const noexcept { return last_error_beats_; }

private:
    PhaseLockOptions options_;
    double base_rate_{1.0};
    double beat_ratio_{1.0};
    double drift_{0.0};
    double last_error_beats_{0.0};
};

}  // namespace dc::analysis
