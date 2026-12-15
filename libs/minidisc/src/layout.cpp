// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/layout.hpp>

#include <string>
#include <vector>

namespace dc::minidisc {

/// Gives the short English name of a mode: "SP", "SP mono", "LP2" or "LP4".
const char* to_string(Mode mode) noexcept {
    switch (mode) {
        case Mode::sp_stereo: return "SP";
        case Mode::sp_mono: return "SP mono";
        case Mode::lp2: return "LP2";
        case Mode::lp4: return "LP4";
    }
    return "SP";
}

/// Gives the clusters of a blank disc with this length in minutes of SP stereo (60, 74 or 80).
s64 disc_clusters(s32 minutes) noexcept {
    // Round down: a disc does not hold a part of a cluster.
    const s64 samples = static_cast<s64>(minutes) * 60 * sample_rate;
    return samples / samples_per_cluster(Mode::sp_stereo);
}

/// Plans a MiniDisc: the clusters of each track, the half-width titles, the group text and the title cells.
Result<DiscPlan> plan_disc(std::span<const PlannedTrack> tracks, const PlanOptions& options) {
    const s32 total_tracks = options.tracks_on_disc + static_cast<s32>(tracks.size());
    if (total_tracks > 255) {
        return fail(ErrorCode::invalid_argument,
                    "A MiniDisc has at most 255 tracks, and the plan gives " + std::to_string(total_tracks) + ".");
    }
    if (auto groups = validate_groups(options.groups, total_tracks); !groups) {
        return groups.error();
    }
    DiscPlan plan;
    const bool lp = options.mode == Mode::lp2 || options.mode == Mode::lp4;
    std::vector<std::string> titles;
    titles.reserve(tracks.size());
    for (const PlannedTrack& track : tracks) {
        PlannedTrackResult result;
        result.title = half_width(track.title);
        result.title_changed = result.title != track.title;
        if (lp && options.lp_prefix && !result.title.starts_with("LP:")) {
            result.title = "LP:" + result.title;
        }
        result.clusters = clusters_for(track.samples, options.mode);
        result.start_cluster = plan.clusters_used;
        plan.clusters_used += result.clusters;
        if (track.samples <= 0) {
            plan.warnings.push_back("The track \"" + track.title + "\" has no audio.");
        }
        titles.push_back(result.title);
        plan.tracks.push_back(std::move(result));
    }
    DiscTitle disc_title;
    disc_title.title = half_width(options.disc_title);
    for (Group group : options.groups) {
        group.name = half_width(group.name);
        disc_title.groups.push_back(std::move(group));
    }
    plan.disc_title_text = format_disc_title(disc_title);
    plan.titles = title_budget(plan.disc_title_text, titles);
    plan.titles.cells_used += options.used_title_cells;
    plan.titles.cells_free -= options.used_title_cells;
    plan.titles.fits = plan.titles.cells_free >= 0;
    plan.clusters_free = options.free_clusters - plan.clusters_used;
    plan.fits = plan.clusters_free >= 0 && plan.titles.fits;
    if (plan.clusters_free < 0) {
        plan.warnings.push_back("The tracks need " + std::to_string(-plan.clusters_free) +
                                " more clusters than the disc has free.");
    }
    if (!plan.titles.fits) {
        plan.warnings.push_back("The titles need " + std::to_string(-plan.titles.cells_free) +
                                " more title cells than the disc has. Make some titles shorter.");
    }
    return plan;
}

}  // namespace dc::minidisc
