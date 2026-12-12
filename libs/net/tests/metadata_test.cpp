// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/metadata.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

namespace dc::net {
namespace {

using namespace std::chrono_literals;

/// The six-track CD of the "Disc ID Calculation" page of MusicBrainz.
DiscToc six_track_disc() {
    return DiscToc{1, {150, 15363, 32314, 46592, 63414, 80489}, 95462};
}

/// A medium with tracks of the lengths of a TOC, each changed by an amount.
MediumInfo medium_like(const DiscToc& toc, std::chrono::milliseconds change) {
    MediumInfo medium;
    for (usize i = 0; i < toc.offsets.size(); ++i) {
        TrackInfo track;
        track.number = static_cast<int>(i) + 1;
        track.length = toc.track_length(i) + change;
        medium.tracks.push_back(track);
    }
    medium.track_count = static_cast<int>(medium.tracks.size());
    return medium;
}

/// The disc IDs agree with the published MusicBrainz examples.
TEST(DiscId, MatchesPublishedExamples) {
    const auto first = musicbrainz_disc_id(six_track_disc());
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(first.value(), "49HHV7Eb8UKF3aQiNmu1GR8vKTY-");

    const auto second = musicbrainz_disc_id(DiscToc{1, {150, 11563, 25174, 45863}, 55370});
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.value(), "nljDXdC8B_pDwbdY1vZJvdrAZI4-");
}

/// A TOC that is not valid gives no disc ID.
TEST(DiscId, RefusesBadTocs) {
    EXPECT_FALSE(musicbrainz_disc_id(DiscToc{}).ok());
    EXPECT_FALSE(musicbrainz_disc_id(DiscToc{1, {150, 100}, 2000}).ok());  // Offsets go down.
    EXPECT_FALSE(musicbrainz_disc_id(DiscToc{1, {150, 1000}, 900}).ok());  // Leadout before the last track.
    EXPECT_EQ(musicbrainz_disc_id(DiscToc{1, {150, 1000}, 900}).error().code, ErrorCode::invalid_argument);
}

/// The lookup TOC is first track, last track, leadout, then the offsets.
TEST(DiscToc, TocStringAndLengths) {
    const DiscToc toc = six_track_disc();
    EXPECT_EQ(musicbrainz_toc_string(toc), "1+6+95462+150+15363+32314+46592+63414+80489");
    EXPECT_EQ(toc.last_track(), 6);
    EXPECT_EQ(toc.track_length(0), 202840ms);  // (15363 - 150) / 75 s
    EXPECT_EQ(toc.track_length(5), 199640ms);  // (95462 - 80489) / 75 s
    EXPECT_EQ(toc.track_length(6), 0ms);
    EXPECT_TRUE(toc.valid());
}

/// A medium with the disc ID matches fully; close lengths match almost fully.
TEST(TocMatch, ScoresDiscIdsCountsAndLengths) {
    const DiscToc toc = six_track_disc();
    MediumInfo exact = medium_like(toc, 0ms);
    EXPECT_NEAR(toc_match(exact, toc), 0.99, 1e-9);
    exact.disc_ids.push_back("49HHV7Eb8UKF3aQiNmu1GR8vKTY-");
    EXPECT_EQ(toc_match(exact, toc, "49HHV7Eb8UKF3aQiNmu1GR8vKTY-"), 1.0);

    EXPECT_NEAR(toc_match(medium_like(toc, 6s), toc), 0.5 + 0.49 * 0.5, 1e-9);  // Half credit at 6 s.
    EXPECT_NEAR(toc_match(medium_like(toc, 20s), toc), 0.5, 1e-9);              // No length credit.

    MediumInfo counted;
    counted.track_count = 6;
    EXPECT_EQ(toc_match(counted, toc), 0.5);  // Same count, no lengths.
    counted.track_count = 12;
    EXPECT_NEAR(toc_match(counted, toc), 0.125, 1e-9);
    EXPECT_EQ(toc_match(MediumInfo{}, toc), 0.0);
}

/// rank_releases() puts the best medium of the best release first.
TEST(RankReleases, SortsByBestMedium) {
    const DiscToc toc = six_track_disc();
    ReleaseInfo wrong_count;
    wrong_count.id = "a";
    wrong_count.media.push_back(MediumInfo{});
    wrong_count.media.back().track_count = 10;

    ReleaseInfo double_album;
    double_album.id = "b";
    double_album.media.push_back(MediumInfo{});
    double_album.media.back().track_count = 9;
    double_album.media.push_back(medium_like(toc, 1s));

    ReleaseInfo loose;
    loose.id = "c";
    loose.media.push_back(medium_like(toc, 9s));

    std::vector<ReleaseInfo> releases{wrong_count, loose, double_album};
    rank_releases(releases, toc);
    ASSERT_EQ(releases.size(), 3U);
    EXPECT_EQ(releases[0].id, "b");
    EXPECT_EQ(releases[0].matched_medium, 1);
    EXPECT_EQ(releases[1].id, "c");
    EXPECT_EQ(releases[2].id, "a");
    EXPECT_GT(releases[0].score, releases[1].score);
    EXPECT_EQ(releases[0].track_count(), 15);
}

/// Durations read minutes and seconds, hours, or seconds only.
TEST(ParseDuration, ReadsCommonForms) {
    EXPECT_EQ(parse_duration("4:05"), 245s);
    EXPECT_EQ(parse_duration(" 1:02:03 "), 3723s);
    EXPECT_EQ(parse_duration("245"), 245s);
    EXPECT_EQ(parse_duration("0:59"), 59s);
    EXPECT_EQ(parse_duration(""), 0ms);
    EXPECT_EQ(parse_duration("4:75"), 0ms);
    EXPECT_EQ(parse_duration("abc"), 0ms);
    EXPECT_EQ(parse_duration("1:2:3:4"), 0ms);
    EXPECT_EQ(parse_duration("4:"), 0ms);
}

}  // namespace
}  // namespace dc::net
