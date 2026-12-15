// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/layout.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

/// A cluster holds 90112 samples in SP stereo, and two or four times more in the long modes.
TEST(Layout, ClusterSizes) {
    EXPECT_EQ(samples_per_cluster(Mode::sp_stereo), 90112);
    EXPECT_EQ(samples_per_cluster(Mode::lp2), 2 * 90112);
    EXPECT_EQ(samples_per_cluster(Mode::lp4), 4 * 90112);
    EXPECT_EQ(clusters_for(0, Mode::sp_stereo), 0);
    EXPECT_EQ(clusters_for(1, Mode::sp_stereo), 1);
    EXPECT_EQ(clusters_for(90112, Mode::sp_stereo), 1);
    EXPECT_EQ(clusters_for(90113, Mode::sp_stereo), 2);
    EXPECT_EQ(disc_clusters(80), 2349);
    EXPECT_STREQ(to_string(Mode::lp4), "LP4");
}

/// A plan gives the clusters, the half-width titles and the group text.
TEST(Layout, PlanFits) {
    const std::vector<PlannedTrack> tracks{{"Caf\xC3\xA9", 44100 * 180}, {"Plain", 44100 * 240}};
    PlanOptions options;
    options.free_clusters = disc_clusters(74);
    options.disc_title = "Album";
    options.groups = {{1, 2, "Side A"}};
    auto plan = plan_disc(tracks, options);
    ASSERT_TRUE(plan.ok());
    const DiscPlan& p = plan.value();
    EXPECT_TRUE(p.fits);
    ASSERT_EQ(p.tracks.size(), 2U);
    EXPECT_EQ(p.tracks[0].title, "Cafe");
    EXPECT_TRUE(p.tracks[0].title_changed);
    EXPECT_FALSE(p.tracks[1].title_changed);
    EXPECT_EQ(p.tracks[0].clusters, clusters_for(44100 * 180, Mode::sp_stereo));
    EXPECT_EQ(p.tracks[1].start_cluster, p.tracks[0].clusters);
    EXPECT_EQ(p.disc_title_text, "0;Album//1-2;Side A//");
    EXPECT_EQ(p.clusters_free, options.free_clusters - p.clusters_used);
}

/// A plan that is too long does not fit, and LP4 makes it fit.
TEST(Layout, PlanTooLong) {
    const std::vector<PlannedTrack> tracks(20, PlannedTrack{"Song", 44100 * 300});
    PlanOptions options;
    options.free_clusters = disc_clusters(80);
    auto sp = plan_disc(tracks, options);
    ASSERT_TRUE(sp.ok());
    EXPECT_FALSE(sp.value().fits);
    EXPECT_FALSE(sp.value().warnings.empty());
    options.mode = Mode::lp4;
    options.lp_prefix = true;
    auto lp4 = plan_disc(tracks, options);
    ASSERT_TRUE(lp4.ok());
    EXPECT_TRUE(lp4.value().fits);
    EXPECT_EQ(lp4.value().tracks[0].title, "LP:Song");
}

/// Bad groups and too many tracks are failures.
TEST(Layout, PlanFailures) {
    const std::vector<PlannedTrack> tracks(3, PlannedTrack{"T", 44100});
    PlanOptions options;
    options.groups = {{2, 4, "Out"}};
    EXPECT_FALSE(plan_disc(tracks, options).ok());
    options.groups.clear();
    options.tracks_on_disc = 253;
    EXPECT_FALSE(plan_disc(tracks, options).ok());
}

}  // namespace
}  // namespace dc::minidisc
