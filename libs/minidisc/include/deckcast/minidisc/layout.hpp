// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The track layout of a MiniDisc master: the recording modes, the clusters that a track uses, and
/// the check of a planned disc against the free space and the title cells. See
/// dub/clean-room/minidisc-format.md, section 10.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/minidisc/titles.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::minidisc {

/// The sample rate of MiniDisc audio.
inline constexpr s32 sample_rate = 44100;

/// The samples of one channel in one sound unit.
inline constexpr s32 samples_per_unit = 512;

/// The recording modes of a MiniDisc track.
enum class Mode {
    sp_stereo,  ///< ATRAC SP, two channels, 292 kbit/s.
    sp_mono,    ///< ATRAC SP, one channel. Twice the time of SP stereo.
    lp2,        ///< ATRAC3 132 kbit/s. Twice the time of SP stereo.
    lp4,        ///< ATRAC3 66 kbit/s. Four times the time of SP stereo.
};

/// Gives the short English name of a mode: "SP", "SP mono", "LP2" or "LP4".
[[nodiscard]] const char* to_string(Mode mode) noexcept;

/// Gives how many times longer a cluster plays in this mode than in SP stereo: 1, 2 or 4.
[[nodiscard]] constexpr s32 time_factor(Mode mode) noexcept {
    switch (mode) {
        case Mode::sp_stereo: return 1;
        case Mode::sp_mono:
        case Mode::lp2: return 2;
        case Mode::lp4: return 4;
    }
    return 1;
}

/// Gives the samples (of each channel, at 44100 Hz) that one cluster holds in this mode.
[[nodiscard]] constexpr s64 samples_per_cluster(Mode mode) noexcept {
    // A cluster has 352 sound units. SP stereo uses two units for 512 samples of both channels.
    return static_cast<s64>(352 / 2) * samples_per_unit * time_factor(mode);
}

/// Gives the clusters that a track of this many samples (each channel) uses. Recording starts on a
/// cluster boundary, so a track uses whole clusters. A track of 0 samples uses 0 clusters.
[[nodiscard]] constexpr s64 clusters_for(s64 samples, Mode mode) noexcept {
    const s64 per_cluster = samples_per_cluster(mode);
    return samples <= 0 ? 0 : (samples + per_cluster - 1) / per_cluster;
}

/// Gives the clusters of a blank disc with this length in minutes of SP stereo (60, 74 or 80).
[[nodiscard]] s64 disc_clusters(s32 minutes) noexcept;

/// A track that is planned for a MiniDisc.
struct PlannedTrack {
    std::string title;  ///< The title as the user typed it (UTF-8).
    s64 samples{0};     ///< The length, in samples of each channel at 44100 Hz.
};

/// The settings of a MiniDisc plan.
struct PlanOptions {
    Mode mode{Mode::sp_stereo};  ///< The recording mode of all tracks.
    s64 free_clusters{0};        ///< The free space of the disc (from the device or disc_clusters()).
    std::string disc_title;      ///< The disc title (UTF-8).
    std::vector<Group> groups;   ///< The groups. Track numbers start at 1.
    bool lp_prefix{false};       ///< Put "LP:" before the title of each LP2 and LP4 track, for old devices.
    s32 used_title_cells{0};     ///< Title cells that the tracks already on the disc use.
    s32 tracks_on_disc{0};       ///< Tracks that are already on the disc. The plan adds its tracks after them.
};

/// The result of a plan for each track.
struct PlannedTrackResult {
    std::string title;          ///< The half-width title that the device gets.
    s64 clusters{0};            ///< The clusters that the track uses.
    s64 start_cluster{0};       ///< The clusters of the plan before this track.
    bool title_changed{false};  ///< The half-width title is not the same as the title that the user typed.
};

/// A checked MiniDisc plan.
struct DiscPlan {
    std::vector<PlannedTrackResult> tracks;  ///< The tracks, in order.
    std::string disc_title_text;             ///< The text of the disc title, with the groups.
    s64 clusters_used{0};                    ///< The clusters of all tracks.
    s64 clusters_free{0};                    ///< The clusters that stay free. Less than 0 when the tracks do not fit.
    TitleBudget titles;                      ///< The use of the title cells.
    bool fits{true};                         ///< The tracks and the titles fit on the disc.
    std::vector<std::string> warnings;       ///< Things that the user should know, in English.
};

/// Plans a MiniDisc: the clusters of each track, the half-width titles, the group text and the title
/// cells. It fails with invalid_argument when a group is not valid or when the disc gets more than
/// 255 tracks. A plan that does not fit is not a failure: see DiscPlan::fits.
[[nodiscard]] Result<DiscPlan> plan_disc(std::span<const PlannedTrack> tracks, const PlanOptions& options);

/// Gives the longest time, in samples of each channel, that free_clusters hold in this mode.
[[nodiscard]] constexpr s64 capacity_samples(s64 free_clusters, Mode mode) noexcept {
    return free_clusters * samples_per_cluster(mode);
}

}  // namespace dc::minidisc
