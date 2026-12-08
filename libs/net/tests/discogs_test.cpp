// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "fake_http.hpp"

#include <deckcast/net/discogs.hpp>

#include <gtest/gtest.h>

namespace dc::net {
namespace {

using namespace std::chrono_literals;
using test::FakeHttpClient;
using test::request_header;

/// A two-CD release in the form of a Discogs release lookup. The data is invented.
constexpr const char* release_json = R"js({
  "id": 4242,
  "master_id": 77,
  "title": "Night Signals",
  "artists": [{"name": "Ada Vale (2)", "anv": "", "join": "&"}, {"name": "The Relays", "anv": "", "join": ""}],
  "year": 1998,
  "released": "1998-04-00",
  "country": "UK",
  "labels": [{"name": "Signal Records (3)", "catno": "SIG 001"}],
  "identifiers": [{"type": "Matrix / Runout", "value": "SIG001-1"}, {"type": "Barcode", "value": "5 012345 678900"}],
  "formats": [{"name": "CD", "qty": "2"}],
  "tracklist": [
    {"position": "", "type_": "heading", "title": "Disc One"},
    {"position": "1-1", "type_": "track", "title": "Opening", "duration": "3:24"},
    {"position": "1-2", "type_": "track", "title": "Static", "duration": "3:46",
     "artists": [{"name": "Guest", "anv": "", "join": ""}]},
    {"position": "", "type_": "index", "title": "Suite",
     "sub_tracks": [{"position": "2-1a", "type_": "track", "title": "Part A", "duration": "1:00"},
                    {"position": "2-1b", "type_": "track", "title": "Part B", "duration": ""}]},
    {"position": "2-2", "type_": "track", "title": "Closing", "duration": "10:01"}
  ]
})js";

/// Client settings with a token and no delays, for fast tests.
DiscogsOptions fast_options() {
    DiscogsOptions options;
    options.user_agent = "DeckCast-Test/1.0";
    options.token = "test-token";
    options.interval = 1ms;
    options.retry.first_delay = 1ms;
    return options;
}

/// Names lose the number that Discogs adds; other brackets stay.
TEST(Discogs, CleansNames) {
    EXPECT_EQ(discogs_clean_name("Nirvana (2)"), "Nirvana");
    EXPECT_EQ(discogs_clean_name("Band (12)"), "Band");
    EXPECT_EQ(discogs_clean_name("Live (Remix)"), "Live (Remix)");
    EXPECT_EQ(discogs_clean_name("(2)"), "(2)");
    EXPECT_EQ(discogs_clean_name("Plain"), "Plain");
}

/// A release lookup reads the fields, the media from the positions, and the sub-tracks.
TEST(Discogs, ParsesARelease) {
    const auto parsed = parse_discogs_release(release_json);
    ASSERT_TRUE(parsed.ok());
    const ReleaseInfo& release = parsed.value();
    EXPECT_EQ(release.source, "discogs");
    EXPECT_EQ(release.id, "4242");
    EXPECT_EQ(release.group_id, "77");
    EXPECT_EQ(release.artist, "Ada Vale & The Relays");
    EXPECT_EQ(release.date, "1998-04");
    EXPECT_EQ(release.country, "UK");
    EXPECT_EQ(release.label, "Signal Records");
    EXPECT_EQ(release.catalog_number, "SIG 001");
    EXPECT_EQ(release.barcode, "5012345678900");
    ASSERT_EQ(release.media.size(), 2U);
    EXPECT_EQ(release.media[0].position, 1);
    EXPECT_EQ(release.media[0].format, "CD");
    ASSERT_EQ(release.media[0].tracks.size(), 2U);
    EXPECT_EQ(release.media[0].tracks[0].length, 204s);
    EXPECT_EQ(release.media[0].tracks[1].artist, "Guest");
    EXPECT_EQ(release.media[0].tracks[0].artist, "");
    ASSERT_EQ(release.media[1].tracks.size(), 3U);
    EXPECT_EQ(release.media[1].tracks[0].title, "Part A");
    EXPECT_EQ(release.media[1].tracks[1].length, 0ms);
    EXPECT_EQ(release.media[1].tracks[2].number, 3);
    EXPECT_EQ(release.media[1].tracks[2].position, "2-2");
}

/// Vinyl sides stay on one medium; the year is the date when "released" is missing.
TEST(Discogs, KeepsVinylSidesOnOneMedium) {
    const auto parsed = parse_discogs_release(R"js({"id": 1, "year": 1979, "formats": [{"name": "Vinyl"}],
        "tracklist": [{"position": "A1", "title": "a"}, {"position": "A2", "title": "b"},
                      {"position": "B1", "title": "c"}]})js");
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value().date, "1979");
    ASSERT_EQ(parsed.value().media.size(), 1U);
    EXPECT_EQ(parsed.value().media[0].tracks.size(), 3U);
    EXPECT_EQ(parsed.value().media[0].format, "Vinyl");
}

/// A search sends the token and the fields, and splits "Artist - Title".
TEST(Discogs, Searches) {
    FakeHttpClient http;
    http.add(200, R"js({"results": [{"id": 4242, "type": "release", "title": "Ada Vale (2) - Night Signals",
        "year": "1998", "country": "UK", "label": ["Signal Records (3)"], "catno": "SIG 001",
        "barcode": ["5012345678900"], "format": ["CD", "Album"], "master_id": 0}]})js");
    DiscogsClient client(http, fast_options());
    ReleaseQuery query;
    query.barcode = "5012345678900";
    const auto found = client.search(query);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 1U);
    const ReleaseInfo& release = found.value()[0];
    EXPECT_EQ(release.id, "4242");
    EXPECT_EQ(release.artist, "Ada Vale");
    EXPECT_EQ(release.title, "Night Signals");
    EXPECT_EQ(release.date, "1998");
    EXPECT_EQ(release.label, "Signal Records");
    EXPECT_EQ(release.group_id, "");
    EXPECT_EQ(release.media[0].format, "CD");
    EXPECT_EQ(http.requests[0].url,
              "https://api.discogs.com/database/search?type=release&barcode=5012345678900&per_page=10");
    EXPECT_EQ(request_header(http.requests[0], "Authorization"), "Discogs token=test-token");
    EXPECT_EQ(request_header(http.requests[0], "User-Agent"), "DeckCast-Test/1.0");
}

/// The search refuses to run without a token or without fields.
TEST(Discogs, SearchNeedsATokenAndFields) {
    FakeHttpClient http;
    DiscogsOptions options = fast_options();
    options.token.clear();
    DiscogsClient anonymous(http, options);
    ReleaseQuery query;
    query.artist = "Ada Vale";
    EXPECT_EQ(anonymous.search(query).error().code, ErrorCode::unsupported);
    DiscogsClient client(http, fast_options());
    EXPECT_EQ(client.search(ReleaseQuery{}).error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(http.requests.empty());
}

/// match_disc() gets each candidate and ranks it against the TOC.
TEST(Discogs, MatchesADisc) {
    FakeHttpClient http;
    http.add(200, R"js({"results": [{"id": 1, "type": "release", "title": "A - Wrong"},
                                  {"id": 4242, "type": "release", "title": "Ada Vale - Night Signals"}]})js");
    http.add(200, R"js({"id": 1, "tracklist": [{"position": "1", "title": "x", "duration": "1:00"}]})js");
    http.add(200, release_json);
    DiscogsClient client(http, fast_options());
    // Disc 1 of the release: 3:24 and 3:46.
    const DiscToc toc{1, {150, 150 + 204 * 75}, 150 + 204 * 75 + 226 * 75};
    ReleaseQuery query;
    query.artist = "Ada Vale";
    query.title = "Night Signals";
    const auto found = client.match_disc(query, toc);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_EQ(found.value().size(), 2U);
    EXPECT_EQ(found.value()[0].id, "4242");
    EXPECT_EQ(found.value()[0].matched_medium, 0);
    EXPECT_NEAR(found.value()[0].score, 0.99, 1e-9);
    EXPECT_EQ(http.requests[1].url, "https://api.discogs.com/releases/1");
    EXPECT_EQ(http.requests[2].url, "https://api.discogs.com/releases/4242");
}

/// When Discogs reports no requests left, the next request waits.
TEST(Discogs, WaitsWhenTheRateLimitIsUsed) {
    FakeHttpClient http;
    http.add(200, release_json, {{"X-Discogs-Ratelimit-Remaining", "0"}});
    http.add(200, release_json, {{"X-Discogs-Ratelimit-Remaining", "59"}});
    DiscogsOptions options = fast_options();
    options.exhausted_wait = 50ms;
    DiscogsClient client(http, options);
    // Start the clock before the first request: the wait starts when its response arrives.
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(client.release("4242").ok());
    ASSERT_TRUE(client.release("4242").ok());
    EXPECT_GE(std::chrono::steady_clock::now() - start, 50ms);
}

}  // namespace
}  // namespace dc::net
