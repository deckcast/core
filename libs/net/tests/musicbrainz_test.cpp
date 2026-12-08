// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "fake_http.hpp"

#include <deckcast/net/musicbrainz.hpp>

#include <gtest/gtest.h>

namespace dc::net {
namespace {

using namespace std::chrono_literals;
using test::FakeHttpClient;
using test::request_header;

/// A release in the form of a MusicBrainz lookup with the includes of ReleaseInfo. The data is invented.
constexpr const char* release_json = R"({
  "id": "11111111-2222-3333-4444-555555555555",
  "title": "Night Signals",
  "date": "1998-04-20",
  "country": "GB",
  "barcode": "5012345678900",
  "artist-credit": [
    {"name": "Ada Vale", "joinphrase": " & ", "artist": {"id": "a1", "name": "Ada Vale"}},
    {"name": "The Relays", "joinphrase": "", "artist": {"id": "a2", "name": "The Relays"}}
  ],
  "release-group": {"id": "rg-1"},
  "label-info": [{"catalog-number": "SIG 001", "label": {"name": "Signal Records"}}],
  "media": [
    {"position": 1, "format": "CD", "title": "", "track-count": 2,
     "discs": [{"id": "49HHV7Eb8UKF3aQiNmu1GR8vKTY-"}],
     "tracks": [
       {"position": 1, "number": "1", "title": "Opening", "length": 204840,
        "artist-credit": [{"name": "Ada Vale", "joinphrase": " & "}, {"name": "The Relays", "joinphrase": ""}],
        "recording": {"id": "rec-1", "title": "Opening", "length": 204840, "isrcs": ["GBAAA9800001"]}},
       {"position": 2, "number": "2", "title": "Static", "length": null,
        "artist-credit": [{"name": "Ada Vale", "joinphrase": " feat. "}, {"name": "Guest", "joinphrase": ""}],
        "recording": {"id": "rec-2", "title": "Static", "length": 226013}}
     ]}
  ]
})";

/// Client settings with no delays, for fast tests.
MusicBrainzOptions fast_options() {
    MusicBrainzOptions options;
    options.user_agent = "DeckCast-Test/1.0 ( https://example.org )";
    options.interval = 0ms;
    options.retry.first_delay = 1ms;
    return options;
}

/// A release lookup reads every field of ReleaseInfo.
TEST(MusicBrainz, ParsesARelease) {
    const auto parsed = parse_musicbrainz_release(release_json);
    ASSERT_TRUE(parsed.ok());
    const ReleaseInfo& release = parsed.value();
    EXPECT_EQ(release.source, "musicbrainz");
    EXPECT_EQ(release.id, "11111111-2222-3333-4444-555555555555");
    EXPECT_EQ(release.title, "Night Signals");
    EXPECT_EQ(release.artist, "Ada Vale & The Relays");
    EXPECT_EQ(release.date, "1998-04-20");
    EXPECT_EQ(release.country, "GB");
    EXPECT_EQ(release.barcode, "5012345678900");
    EXPECT_EQ(release.group_id, "rg-1");
    EXPECT_EQ(release.label, "Signal Records");
    EXPECT_EQ(release.catalog_number, "SIG 001");
    ASSERT_EQ(release.media.size(), 1U);
    const MediumInfo& medium = release.media[0];
    EXPECT_EQ(medium.format, "CD");
    EXPECT_EQ(medium.disc_ids, std::vector<std::string>{"49HHV7Eb8UKF3aQiNmu1GR8vKTY-"});
    ASSERT_EQ(medium.tracks.size(), 2U);
    EXPECT_EQ(medium.tracks[0].title, "Opening");
    EXPECT_EQ(medium.tracks[0].artist, "");  // The same as the release artist.
    EXPECT_EQ(medium.tracks[0].length, 204840ms);
    EXPECT_EQ(medium.tracks[0].recording_id, "rec-1");
    EXPECT_EQ(medium.tracks[0].isrcs, std::vector<std::string>{"GBAAA9800001"});
    EXPECT_EQ(medium.tracks[1].artist, "Ada Vale feat. Guest");
    EXPECT_EQ(medium.tracks[1].length, 226013ms);  // From the recording when the track has none.
    EXPECT_EQ(medium.tracks[1].number, 2);
}

/// Text that is not JSON gives a parse error.
TEST(MusicBrainz, RefusesBadJson) {
    EXPECT_EQ(parse_musicbrainz_release("{not json").error().code, ErrorCode::parse);
    EXPECT_EQ(parse_musicbrainz_release("[1,2]").error().code, ErrorCode::parse);
}

/// A disc lookup sends the disc ID, the TOC and the User-Agent, and ranks the releases.
TEST(MusicBrainz, LooksUpADisc) {
    FakeHttpClient http;
    // Two releases: the second holds the disc ID, so it must be first after ranking.
    http.add(200,
             std::string(R"({"releases": [{"id": "other", "media": [{"track-count": 6}]}, )") + release_json + "]}");
    MusicBrainzClient client(http, fast_options());
    const DiscToc toc{1, {150, 15363, 32314, 46592, 63414, 80489}, 95462};
    const auto found = client.lookup_disc(toc);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 2U);
    EXPECT_EQ(found.value()[0].title, "Night Signals");
    EXPECT_EQ(found.value()[0].score, 1.0);
    EXPECT_EQ(found.value()[0].matched_medium, 0);
    EXPECT_EQ(found.value()[1].id, "other");

    ASSERT_EQ(http.requests.size(), 1U);
    EXPECT_EQ(http.requests[0].url,
              "https://musicbrainz.org/ws/2/discid/49HHV7Eb8UKF3aQiNmu1GR8vKTY-"
              "?toc=1+6+95462+150+15363+32314+46592+63414+80489&cdstubs=no"
              "&inc=artist-credits+labels+recordings+release-groups+isrcs&fmt=json");
    EXPECT_EQ(request_header(http.requests[0], "User-Agent"), "DeckCast-Test/1.0 ( https://example.org )");
    EXPECT_EQ(request_header(http.requests[0], "Accept"), "application/json");
}

/// An unknown disc gives not_found.
TEST(MusicBrainz, UnknownDiscIsNotFound) {
    FakeHttpClient http;
    http.add(404, R"({"error": "Not Found"})");
    MusicBrainzClient client(http, fast_options());
    const auto found = client.lookup_disc(DiscToc{1, {150, 11563, 25174, 45863}, 55370});
    ASSERT_FALSE(found.ok());
    EXPECT_EQ(found.error().code, ErrorCode::not_found);
}

/// A release search sends a Lucene query and reads the scores.
TEST(MusicBrainz, SearchesReleases) {
    FakeHttpClient http;
    http.add(200, R"({"releases": [{"id": "r1", "score": 100, "title": "Night Signals",
                    "media": [{"format": "CD", "track-count": 11}]}]})");
    MusicBrainzClient client(http, fast_options());
    ReleaseQuery query;
    query.barcode = "5012345678900";
    query.title = "Say \"Hi\"";
    query.limit = 5;
    const auto found = client.search_releases(query);
    ASSERT_TRUE(found.ok());
    ASSERT_EQ(found.value().size(), 1U);
    EXPECT_EQ(found.value()[0].score, 1.0);
    EXPECT_EQ(found.value()[0].track_count(), 11);
    EXPECT_EQ(http.requests[0].url, "https://musicbrainz.org/ws/2/release?query=" +
                                        url_encode("barcode:\"5012345678900\" AND release:\"Say \\\"Hi\\\"\"") +
                                        "&limit=5&fmt=json");
    EXPECT_FALSE(client.search_releases(ReleaseQuery{}).ok());
}

/// A recording search reads the recordings and their releases.
TEST(MusicBrainz, SearchesRecordings) {
    FakeHttpClient http;
    http.add(200, R"({"recordings": [{"id": "rec-1", "score": 97, "title": "Opening", "length": 204840,
                    "artist-credit": [{"name": "Ada Vale"}], "isrcs": ["GBAAA9800001"],
                    "releases": [{"id": "r1", "title": "Night Signals"}]}]})");
    MusicBrainzClient client(http, fast_options());
    const auto found = client.search_recordings("Ada Vale", "Opening");
    ASSERT_TRUE(found.ok());
    ASSERT_EQ(found.value().size(), 1U);
    const RecordingMatch& match = found.value()[0];
    EXPECT_EQ(match.id, "rec-1");
    EXPECT_EQ(match.score, 97);
    EXPECT_EQ(match.artist, "Ada Vale");
    EXPECT_EQ(match.length, 204840ms);
    EXPECT_EQ(match.release_ids, std::vector<std::string>{"r1"});
    EXPECT_EQ(match.release_titles, std::vector<std::string>{"Night Signals"});
    EXPECT_FALSE(client.search_recordings("Ada Vale", "").ok());
}

/// Cover URLs name the size; a download gives the bytes and the type.
TEST(CoverArtArchive, MakesUrlsAndDownloads) {
    FakeHttpClient http;
    http.add(200, "\xFF\xD8\xFF", {{"Content-Type", "image/jpeg"}});
    http.add(404, "");
    MusicBrainzClient client(http, fast_options());
    EXPECT_EQ(client.front_cover_url("r1", 500), "https://coverartarchive.org/release/r1/front-500");
    EXPECT_EQ(client.front_cover_url("r1", 0), "https://coverartarchive.org/release/r1/front");
    const auto image = client.front_cover("r1", 250);
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value().content_type, "image/jpeg");
    EXPECT_EQ(image.value().data, "\xFF\xD8\xFF");
    EXPECT_EQ(http.requests[0].url, "https://coverartarchive.org/release/r1/front-250");
    const auto missing = client.front_cover("r2");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
}

/// Busy responses are tried again; a server error after that is an io error.
TEST(MusicBrainz, RetriesAndReportsServerErrors) {
    FakeHttpClient http;
    http.add(503, "");
    http.add(200, release_json);
    http.add(500, "");
    MusicBrainzClient client(http, fast_options());
    EXPECT_TRUE(client.release("11111111-2222-3333-4444-555555555555").ok());
    const auto failed = client.release("x");
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().code, ErrorCode::io);
    EXPECT_EQ(http.requests.size(), 3U);
}

}  // namespace
}  // namespace dc::net
