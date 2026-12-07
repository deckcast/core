// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/formats/m3u.hpp>

#include <gtest/gtest.h>

#include <filesystem>

#include "bytes.hpp"

namespace {

using dc::formats::Playlist;

/// Checks a playlist with #EXTINF lines, attributes, a URL, CRLF line ends and a byte order mark.
TEST(M3u, ParsesExtendedPlaylist) {
    constexpr std::string_view text =
        "\xEF\xBB\xBF#EXTM3U\r\n"
        "#EXTINF:215,Artist - Song, Part 1\r\n"
        "Music/Artist/01 Song.flac\r\n"
        "\r\n"
        "# A plain comment\r\n"
        "#EXTINF:-1 tvg-name=\"A, B\",Live stream\r\n"
        "http://example.com/stream\r\n"
        "#EXTINF:12.5,\r\n"
        "C:\\Music\\track.mp3\r\n"
        "plain.mp3\r\n";
    const Playlist p = dc::formats::parse_m3u(text);
    ASSERT_EQ(p.entries.size(), 4U);
    EXPECT_EQ(p.entries[0].location, "Music/Artist/01 Song.flac");
    EXPECT_EQ(p.entries[0].duration_s, 215.0);
    EXPECT_EQ(p.entries[0].title, "Artist - Song, Part 1");
    EXPECT_EQ(p.entries[1].location, "http://example.com/stream");
    EXPECT_FALSE(p.entries[1].duration_s);
    EXPECT_EQ(p.entries[1].title, "Live stream");
    EXPECT_EQ(p.entries[2].duration_s, 12.5);
    EXPECT_EQ(p.entries[2].title, "");
    EXPECT_EQ(p.entries[3].location, "plain.mp3");
    EXPECT_FALSE(p.entries[3].duration_s);
}

/// Checks that a plain M3U (a list of paths) is parsed.
TEST(M3u, ParsesPlainList) {
    const Playlist p = dc::formats::parse_m3u("a.mp3\nb.mp3");
    ASSERT_EQ(p.entries.size(), 2U);
    EXPECT_EQ(p.entries[1].location, "b.mp3");
}

/// Checks the written text and that it parses back to the same entries.
TEST(M3u, FormatsAndRoundTrips) {
    Playlist p;
    p.entries.push_back({"a.flac", 61.6, "Artist - Title"});
    p.entries.push_back({"b.mp3", std::nullopt, ""});
    p.entries.push_back({"c.wav", std::nullopt, "No length"});
    const std::string text = dc::formats::format_m3u8(p);
    EXPECT_EQ(text, "#EXTM3U\n#EXTINF:62,Artist - Title\na.flac\nb.mp3\n#EXTINF:-1,No length\nc.wav\n");
    const Playlist back = dc::formats::parse_m3u(text);
    ASSERT_EQ(back.entries.size(), 3U);
    EXPECT_EQ(back.entries[0].duration_s, 62.0);
    EXPECT_EQ(back.entries[2].title, "No length");
    EXPECT_FALSE(back.entries[2].duration_s);
}

/// Checks URL detection.
TEST(M3u, DetectsUrls) {
    EXPECT_TRUE(dc::formats::is_url("http://x/y"));
    EXPECT_TRUE(dc::formats::is_url("rtsp://x"));
    EXPECT_TRUE(dc::formats::is_url("file:///music/a.mp3"));
    EXPECT_FALSE(dc::formats::is_url("C://Music/a.mp3"));
    EXPECT_FALSE(dc::formats::is_url("Music/a.mp3"));
    EXPECT_FALSE(dc::formats::is_url("1http://x"));
}

/// Checks that locations resolve against the playlist folder.
TEST(M3u, ResolvesLocations) {
    const std::filesystem::path dir = std::filesystem::path("lists") / "rock";
    EXPECT_EQ(dc::formats::resolve_location(dir, "../a.mp3"), (std::filesystem::path("lists") / "a.mp3"));
    EXPECT_EQ(dc::formats::resolve_location(dir, "sub\\b.mp3"), (dir / "sub" / "b.mp3"));
    EXPECT_FALSE(dc::formats::resolve_location(dir, "https://x/y.mp3"));
    EXPECT_FALSE(dc::formats::resolve_location(dir, ""));
    const auto absolute = std::filesystem::temp_directory_path() / "a.mp3";
    EXPECT_EQ(dc::formats::resolve_location(dir, dc::path_to_utf8(absolute)), absolute.lexically_normal());
}

/// Checks the locations that the writer makes.
TEST(M3u, MakesLocations) {
    const auto base = std::filesystem::temp_directory_path() / "lists";
    EXPECT_EQ(dc::formats::make_location(base, base / "sub" / "a.mp3"), "sub/a.mp3");
    const auto outside = std::filesystem::temp_directory_path() / "other" / "b.mp3";
    EXPECT_EQ(dc::formats::make_location(base, outside), dc::path_to_utf8(outside.lexically_normal()));
}

/// Checks writing and reading a file on disk, with non-ASCII text.
TEST(M3u, FileRoundTrip) {
    const auto file = dc::formats::test::temp_file("m3u_round_trip.m3u8");
    Playlist p;
    p.entries.push_back({"M\xC3\xBCsik/\xE6\x97\xA5\xE6\x9C\xAC.flac", 100.0, "Bj\xC3\xB6rk - J\xC3\xB3ga"});
    ASSERT_TRUE(dc::formats::write_m3u8(file, p).ok());
    const auto back = dc::formats::read_m3u(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(back.ok());
    ASSERT_EQ(back.value().entries.size(), 1U);
    EXPECT_EQ(back.value().entries[0].location, p.entries[0].location);
    EXPECT_EQ(back.value().entries[0].title, p.entries[0].title);
}

}  // namespace
