// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "fake_http.hpp"

#include <deckcast/net/lyrics.hpp>

#include <gtest/gtest.h>

namespace dc::net {
namespace {

using namespace std::chrono_literals;
using test::FakeHttpClient;

/// Client settings with no delays, for fast tests.
LrclibOptions fast_options() {
    LrclibOptions options;
    options.user_agent = "DeckCast-Test/1.0";
    options.interval = 0ms;
    options.retry.first_delay = 1ms;
    return options;
}

/// Time tags with two or three decimals, and several tags on one line.
TEST(ParseLrc, ReadsTimeTags) {
    const auto lines =
        parse_lrc("[ar:Someone]\n[00:12.50]First line\r\n[00:05.123][01:00.00] Chorus\n[00:20]\nno tag\n");
    ASSERT_EQ(lines.size(), 4U);
    EXPECT_EQ(lines[0].time, 5123ms);
    EXPECT_EQ(lines[0].text, "Chorus");
    EXPECT_EQ(lines[1].time, 12500ms);
    EXPECT_EQ(lines[1].text, "First line");
    EXPECT_EQ(lines[2].time, 20000ms);
    EXPECT_EQ(lines[2].text, "");
    EXPECT_EQ(lines[3].time, 60000ms);
}

/// The offset tag moves every line; times stay at zero or more.
TEST(ParseLrc, AppliesTheOffset) {
    const auto lines = parse_lrc("[offset:+500]\n[00:01.00]a\n[00:00.20]b\n");
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(lines[0].time, 0ms);
    EXPECT_EQ(lines[1].time, 500ms);
    EXPECT_TRUE(parse_lrc("").empty());
    EXPECT_TRUE(parse_lrc("[99:99.99]bad\n[1:2:3:4]bad").empty());
}

/// Word times of the enhanced format. The last time of a line is the end of its last word.
TEST(ParseLrc, ReadsWordTimes) {
    const auto lines = parse_lrc(
        "[00:10.00]<00:10.00> Hello <00:10.50> big <00:11.25> world <00:12.00>\n"
        "[00:20.00][00:40.00]<00:20.00>One <00:20.40>two\n[00:30.00]I <3 you\n");
    ASSERT_EQ(lines.size(), 4U);
    EXPECT_EQ(lines[0].text, "Hello big world");
    ASSERT_EQ(lines[0].words.size(), 3U);
    EXPECT_EQ(lines[0].words[1].text, "big");
    EXPECT_EQ(lines[0].words[1].time, 10500ms);
    EXPECT_EQ(lines[0].end, 12000ms);
    EXPECT_EQ(lines[1].text, "One two");
    EXPECT_FALSE(lines[1].end.has_value());
    EXPECT_EQ(lines[2].text, "I <3 you");
    EXPECT_TRUE(lines[2].words.empty());
    ASSERT_EQ(lines[3].words.size(), 2U);
    EXPECT_EQ(lines[3].words[1].time, 40400ms);
}

/// The offset tag also moves the words. A syllable time in the middle of a word keeps the word together in the text.
TEST(ParseLrc, MovesWordTimesWithTheOffset) {
    const auto lines = parse_lrc("[offset:500]\n[00:01.00]<00:01.00>Kara<00:01.50>oke<00:02.00>\n");
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_EQ(lines[0].text, "Karaoke");
    ASSERT_EQ(lines[0].words.size(), 2U);
    EXPECT_EQ(lines[0].words[1].time, 1000ms);
    EXPECT_EQ(lines[0].end, 1500ms);
}

/// A lookup sends the track signature and reads the lyrics.
TEST(Lrclib, GetsLyrics) {
    FakeHttpClient http;
    http.add(200, R"({"id": 3396226, "trackName": "Opening", "artistName": "Ada Vale", "albumName": "Night Signals",
        "duration": 204.8, "instrumental": false, "plainLyrics": "First line",
        "syncedLyrics": "[00:12.50] First line\n[00:15.00] Second line"})");
    LrclibClient client(http, fast_options());
    LyricsQuery query;
    query.artist = "Ada Vale";
    query.title = "Opening";
    query.album = "Night Signals";
    query.length = 204840ms;
    const auto lyrics = client.get(query);
    ASSERT_TRUE(lyrics.ok()) << lyrics.error().message;
    EXPECT_EQ(lyrics.value().id, "3396226");
    EXPECT_EQ(lyrics.value().length, 204800ms);
    EXPECT_FALSE(lyrics.value().instrumental);
    EXPECT_EQ(lyrics.value().plain, "First line");
    ASSERT_EQ(lyrics.value().lines.size(), 2U);
    EXPECT_EQ(lyrics.value().lines[1].text, "Second line");
    EXPECT_EQ(http.requests[0].url,
              "https://lrclib.net/api/get?artist_name=Ada%20Vale&track_name=Opening&album_name=Night%20Signals"
              "&duration=205");
}

/// Missing lyrics give not_found; a lookup without a title is refused.
TEST(Lrclib, ReportsMissingLyrics) {
    FakeHttpClient http;
    http.add(404, R"({"code": 404, "name": "TrackNotFound"})");
    LrclibClient client(http, fast_options());
    LyricsQuery query;
    query.artist = "Ada Vale";
    query.title = "Unknown";
    EXPECT_EQ(client.get(query).error().code, ErrorCode::not_found);
    query.title.clear();
    EXPECT_EQ(client.get(query).error().code, ErrorCode::invalid_argument);
}

/// A search gives every result.
TEST(Lrclib, Searches) {
    FakeHttpClient http;
    http.add(200, R"([{"id": 1, "trackName": "A", "instrumental": true}, {"id": 2, "trackName": "B"}])");
    LrclibClient client(http, fast_options());
    const auto found = client.search("ada vale");
    ASSERT_TRUE(found.ok());
    ASSERT_EQ(found.value().size(), 2U);
    EXPECT_TRUE(found.value()[0].instrumental);
    EXPECT_EQ(found.value()[1].title, "B");
    EXPECT_EQ(http.requests[0].url, "https://lrclib.net/api/search?q=ada%20vale");
}

}  // namespace
}  // namespace dc::net
