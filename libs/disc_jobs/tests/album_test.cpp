// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <string>

#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/demo_disc.hpp>

namespace dc::disc_jobs {
namespace {

/// Gives the value of a tag, or an empty string.
std::string tag(const std::vector<std::pair<std::string, std::string>>& tags, const std::string& key) {
    for (const auto& [k, v] : tags) {
        if (k == key) {
            return v;
        }
    }
    return {};
}

/// Checks the album and track text from CD-TEXT, and that a performer equal to the album artist is dropped.
TEST(Album, FromCdText) {
    cd::CdText text;
    cd::CdTextBlock block;
    block.album.title = "Night Shift";
    block.album.performer = "Ann";
    block.album.code = "0123456789012";
    block.genre_text = "Electronic";
    cd::CdTextEntry t1;
    t1.title = "Open";
    t1.performer = "Ann";
    cd::CdTextEntry t2;
    t2.title = "Close";
    t2.performer = "Ann and Bo";
    t2.code = "USABC2600001";
    block.tracks = {t1, t2};
    text.blocks.push_back(block);

    const auto album = album_from_cd_text(text, 1, 3);
    EXPECT_EQ(album.artist, "Ann");
    EXPECT_EQ(album.title, "Night Shift");
    EXPECT_EQ(album.genre, "Electronic");
    ASSERT_EQ(album.tracks.size(), 3U);
    EXPECT_EQ(album.tracks[0].title, "Open");
    EXPECT_TRUE(album.tracks[0].artist.empty());
    EXPECT_EQ(album.tracks[1].artist, "Ann and Bo");
    EXPECT_EQ(album.tracks[1].isrc, "USABC2600001");
    EXPECT_TRUE(album.tracks[2].title.empty());
    EXPECT_EQ(album.tracks[2].number, 3);
}

/// Checks that the CD-TEXT of the album has the text of the user, and keeps the other fields of the disc.
TEST(Album, CdTextOfTheAlbum) {
    AlbumMetadata album = empty_album(1, 2);
    album.title = "User Title";
    album.artist = "Ann";
    album.tracks[0].title = "One";
    album.tracks[0].composer = "Di";
    album.tracks[1].title = "Two";
    album.tracks[1].artist = "Cy";
    DiscInfo disc;
    EXPECT_FALSE(album_cd_text(disc, album).has_value());

    cd::CdTextBlock block;
    block.language = 0x08;
    block.album.title = "Disc Title";
    block.album.message = "Hello";
    block.tracks.resize(2);
    block.tracks[0].title = "Disc One";
    disc.cd_text = cd::CdText{};
    disc.cd_text->blocks.push_back(block);
    const auto text = album_cd_text(disc, album);
    ASSERT_TRUE(text.has_value());
    const auto& b = text->blocks[0];
    EXPECT_EQ(b.language, 0x08);
    EXPECT_EQ(b.album.message, "Hello");
    EXPECT_EQ(b.album.title, "User Title");
    EXPECT_EQ(b.album.performer, "Ann");
    EXPECT_EQ(b.tracks[0].title, "One");
    EXPECT_EQ(b.tracks[0].performer, "Ann");
    EXPECT_EQ(b.tracks[0].songwriter, "Di");
    EXPECT_EQ(b.tracks[1].performer, "Cy");
}

/// Checks the medium of a release for a disc: the matched medium, else the medium whose tracks fit the TOC.
TEST(Album, MatchMedium) {
    const DiscInfo disc = demo_disc_info();
    net::ReleaseInfo release;
    EXPECT_EQ(match_medium(release, disc), -1);
    net::MediumInfo vinyl;
    vinyl.format = "Vinyl";
    vinyl.track_count = 3;
    net::MediumInfo cd;
    cd.format = "CD";
    cd.track_count = static_cast<int>(disc.toc.tracks.size());
    release.media = {vinyl, cd};
    EXPECT_EQ(match_medium(release, disc), 1);
    release.matched_medium = 0;
    EXPECT_EQ(match_medium(release, disc), 0);
}

/// Checks the album from a release and its matched medium.
TEST(Album, FromRelease) {
    net::ReleaseInfo release;
    release.source = "musicbrainz";
    release.id = "rel-1";
    release.title = "Two Discs";
    release.artist = "Cy";
    release.date = "2025-04-01";
    release.matched_medium = 1;
    net::MediumInfo m1;
    m1.position = 1;
    net::MediumInfo m2;
    m2.position = 2;
    m2.disc_ids = {"disc-2"};
    net::TrackInfo a;
    a.title = "Second A";
    a.recording_id = "rec-a";
    a.isrcs = {"USABC2600002"};
    net::TrackInfo b;
    b.title = "Second B";
    b.artist = "Cy feat. Di";
    m2.tracks = {a, b};
    release.media = {m1, m2};

    const auto album = album_from_release(release, -1, 1);
    EXPECT_EQ(album.title, "Two Discs");
    EXPECT_EQ(album.release_id, "rel-1");
    EXPECT_EQ(album.disc_id, "disc-2");
    EXPECT_EQ(album.disc_number, 2);
    EXPECT_EQ(album.disc_count, 2);
    ASSERT_EQ(album.tracks.size(), 2U);
    EXPECT_EQ(album.tracks[0].isrc, "USABC2600002");
    EXPECT_EQ(album.tracks[1].artist, "Cy feat. Di");

    const auto tags = track_tags(album, 2, 2);
    EXPECT_EQ(tag(tags, "artist"), "Cy feat. Di");
    EXPECT_EQ(tag(tags, "album_artist"), "Cy");
    EXPECT_EQ(tag(tags, "track"), "2/2");
    EXPECT_EQ(tag(tags, "disc"), "2/2");
    EXPECT_EQ(tag(tags, "date"), "2025-04-01");
    EXPECT_EQ(tag(tags, "MUSICBRAINZ_ALBUMID"), "rel-1");
    const auto first = track_tags(album, 1, 2);
    EXPECT_EQ(tag(first, "artist"), "Cy");
    EXPECT_EQ(tag(first, "MUSICBRAINZ_TRACKID"), "rec-a");
}

/// Checks that empty values give no tag, and that one disc gives no disc tag.
TEST(Album, EmptyValuesGiveNoTags) {
    const auto album = empty_album(1, 4);
    const auto tags = track_tags(album, 3, 4);
    ASSERT_EQ(tags.size(), 1U);
    EXPECT_EQ(tags[0].first, "track");
    EXPECT_EQ(tags[0].second, "3/4");
}

}  // namespace
}  // namespace dc::disc_jobs

namespace dc::disc_jobs {
namespace {

/// Checks that choose_album uses the release, then CD-TEXT, then empty titles, and adds the disc facts.
TEST(Album, ChooseAlbumFallsBack) {
    cd::Toc toc;
    for (int i = 0; i < 2; ++i) {
        cd::TocTrack t;
        t.number = i + 1;
        t.lba = i * 1000;
        toc.tracks.push_back(t);
    }
    toc.leadout = 2000;
    auto disc = identify_disc(toc, {}, std::nullopt).value();
    disc.isrcs = {"", "USABC2600009"};
    disc.mcn = "0000000000017";

    const auto empty = choose_album(disc, {}, -1);
    ASSERT_EQ(empty.tracks.size(), 2U);
    EXPECT_EQ(empty.tracks[1].isrc, "USABC2600009");
    EXPECT_EQ(empty.barcode, "0000000000017");
    EXPECT_EQ(empty.disc_id, disc.musicbrainz_id);

    cd::CdText text;
    cd::CdTextBlock block;
    block.album.title = "From CD-TEXT";
    text.blocks.push_back(block);
    disc.cd_text = text;
    EXPECT_EQ(choose_album(disc, {}, -1).title, "From CD-TEXT");

    net::ReleaseInfo release;
    release.title = "From MusicBrainz";
    net::MediumInfo m;
    net::TrackInfo only;
    only.title = "First";
    m.tracks = {only};
    release.media = {m};
    const auto chosen = choose_album(disc, {release}, 0);
    EXPECT_EQ(chosen.title, "From MusicBrainz");
    ASSERT_EQ(chosen.tracks.size(), 2U);
    EXPECT_EQ(chosen.tracks[0].title, "First");
    EXPECT_EQ(chosen.tracks[1].number, 2);
    EXPECT_EQ(choose_album(disc, {release}, 5).title, "From CD-TEXT");
}

}  // namespace
}  // namespace dc::disc_jobs
