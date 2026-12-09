// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/playlist_file.hpp>

#include <gtest/gtest.h>

#include <fstream>

#include "common.hpp"
#include "test_util.hpp"

namespace {

using dc::exchange::PlaylistFormat;
using dc::exchange::PlaylistItem;

/// Checks extended M3U: lengths, titles, comments, relative paths, Windows separators and file URLs.
TEST(PlaylistFile, ParseM3u) {
    const std::string text =
        "\xEF\xBB\xBF#EXTM3U\r\n#PLAYLIST:Friday\r\n#EXTINF:215,Artist - Song\r\nsongs/a.mp3\r\n"
        "# a comment\r\n\r\n#EXTINF:-1,Radio\r\nhttp://radio.example.org:8000/live\r\n"
        "sub\\b.flac\r\nfile:///music/My%20Song.mp3\r\n/abs/c.wav\r\n";
    auto parsed = dc::exchange::parse_playlist(text, PlaylistFormat::m3u, "/lists");
    ASSERT_TRUE(parsed.ok()) << parsed.error().message;
    const auto& p = parsed.value();
    EXPECT_EQ(p.name, "Friday");
    ASSERT_EQ(p.items.size(), 5U);
    EXPECT_EQ(p.items[0].path, std::filesystem::path("/lists/songs/a.mp3"));
    EXPECT_EQ(p.items[0].title, "Artist - Song");
    EXPECT_EQ(p.items[0].length_s, 215.0);
    EXPECT_EQ(dc::path_to_utf8(p.items[1].path), "http://radio.example.org:8000/live");
    EXPECT_FALSE(p.items[1].length_s.has_value());
    EXPECT_EQ(p.items[2].path, std::filesystem::path("/lists/sub/b.flac"));
    EXPECT_TRUE(p.items[2].title.empty());
    EXPECT_EQ(p.items[3].path, std::filesystem::path("/music/My Song.mp3"));
    EXPECT_EQ(p.items[4].path, std::filesystem::path("/abs/c.wav"));
}

/// Checks that an M3U that is not UTF-8 is read as Latin-1.
TEST(PlaylistFile, Latin1M3u) {
    const std::string text = "#EXTINF:1,Bj\xF6rk\n/m/Bj\xF6rk.mp3\n";
    auto parsed = dc::exchange::parse_playlist(text, PlaylistFormat::m3u, {});
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value().items[0].title, "Bj\xC3\xB6rk");
}

/// Checks PLS: numbered keys in any order, and a missing section.
TEST(PlaylistFile, ParsePls) {
    const std::string text =
        "[playlist]\nTitle2=Two\nFile2=two.ogg\nFile1=/one.mp3\nLength1=61\nLength2=-1\nNumberOfEntries=2\n"
        "Version=2\n";
    auto parsed = dc::exchange::parse_playlist(text, PlaylistFormat::pls, "/base");
    ASSERT_TRUE(parsed.ok()) << parsed.error().message;
    ASSERT_EQ(parsed.value().items.size(), 2U);
    EXPECT_EQ(parsed.value().items[0].path, std::filesystem::path("/one.mp3"));
    EXPECT_EQ(parsed.value().items[0].length_s, 61.0);
    EXPECT_EQ(parsed.value().items[1].path, std::filesystem::path("/base/two.ogg"));
    EXPECT_EQ(parsed.value().items[1].title, "Two");
    EXPECT_EQ(dc::exchange::parse_playlist("File1=x\n", PlaylistFormat::pls, {}).error().code, dc::ErrorCode::parse);
}

/// Checks that each format reads back what it wrote, with relative paths.
TEST(PlaylistFile, RoundTrip) {
    dc::exchange::test::TempFolder folder("round_trip");
    dc::exchange::PlaylistFile p;
    p.name = "Set";
    p.items.push_back({folder.path() / "music" / "a b.mp3", "A", 200.0});
    p.items.push_back({"/elsewhere/c.flac", "", std::nullopt});
    for (const char* name : {"set.m3u", "set.m3u8", "set.pls"}) {
        const auto file = folder.path() / name;
        auto format = dc::exchange::playlist_format_of(file);
        ASSERT_TRUE(format.ok());
        ASSERT_TRUE(dc::exchange::write_playlist(file, p, format.value(), true).ok());
        auto text = dc::exchange::detail::read_file(file);
        ASSERT_TRUE(text.ok());
        EXPECT_NE(text.value().find("music/a b.mp3"), std::string::npos) << name;
        auto back = dc::exchange::read_playlist(file);
        ASSERT_TRUE(back.ok()) << back.error().message;
        ASSERT_EQ(back.value().items.size(), 2U) << name;
        EXPECT_EQ(back.value().items[0].path, p.items[0].path) << name;
        EXPECT_EQ(back.value().items[0].title, "A") << name;
        EXPECT_EQ(back.value().items[0].length_s, 200.0) << name;
        EXPECT_EQ(back.value().items[1].path, p.items[1].path) << name;
    }
    EXPECT_EQ(dc::exchange::playlist_format_of("x.txt").error().code, dc::ErrorCode::unsupported);
}

/// Checks the import of a playlist into the library, a second import that finds the tracks, the
/// path map, and the export.
TEST(PlaylistFile, ImportAndExport) {
    dc::exchange::test::TempFolder folder("import");
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    const auto file = folder.path() / "old.m3u8";
    {
        std::ofstream out(file);
        out << "#EXTM3U\n#EXTINF:100,First\nC:\\Music\\1.mp3\n#EXTINF:50,Second\nC:\\Music\\2.mp3\n";
    }
    dc::exchange::ImportOptions options;
    options.path_prefixes.push_back({"C:/Music/", "/home/dj/Music/"});
    dc::exchange::Report report;
    auto id = dc::exchange::import_playlist(*lib, file, options, report);
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(report.tracks_added, 2);
    EXPECT_EQ(report.playlists, 1);
    auto tracks = lib->playlist_tracks(id.value());
    ASSERT_EQ(tracks.value().size(), 2U);
    auto first = lib->find_track(tracks.value()[0]).value();
    ASSERT_TRUE(first);
    EXPECT_EQ(first->path, std::filesystem::path("/home/dj/Music/1.mp3"));
    EXPECT_EQ(first->title, "First");
    EXPECT_EQ(first->length_ms, 100000);
    EXPECT_EQ(lib->playlists().value().at(0).name, "old");

    dc::exchange::Report again;
    ASSERT_TRUE(dc::exchange::import_playlist(*lib, file, options, again).ok());
    EXPECT_EQ(again.tracks_added, 0);
    EXPECT_EQ(lib->track_count().value(), 2);

    const auto out = folder.path() / "out.pls";
    auto exported = dc::exchange::export_playlist(*lib, id.value(), out);
    ASSERT_TRUE(exported.ok()) << exported.error().message;
    EXPECT_EQ(exported.value().tracks_written, 2);
    auto back = dc::exchange::read_playlist(out);
    ASSERT_TRUE(back.ok());
    ASSERT_EQ(back.value().items.size(), 2U);
    EXPECT_EQ(back.value().items[1].path, std::filesystem::path("/home/dj/Music/2.mp3"));
}

/// Checks the URL helpers.
TEST(PlaylistFile, FileUrls) {
    using dc::exchange::detail::file_url;
    using dc::exchange::detail::path_from_file_url;
    EXPECT_EQ(file_url("/music/a b&c.mp3"), "file://localhost/music/a%20b%26c.mp3");
    EXPECT_EQ(path_from_file_url("file://localhost/music/a%20b%26c.mp3").value(),
              std::filesystem::path("/music/a b&c.mp3"));
    EXPECT_EQ(dc::path_to_utf8(path_from_file_url("file://localhost/C:/Music/x.mp3").value()), "C:/Music/x.mp3");
    EXPECT_FALSE(path_from_file_url("http://x/y").has_value());
    EXPECT_EQ(dc::exchange::detail::percent_decode("%zz%41"), "%zzA");
    EXPECT_TRUE(dc::exchange::detail::is_utf8("\xC3\xA9"));
    EXPECT_FALSE(dc::exchange::detail::is_utf8("\xC3"));
    EXPECT_FALSE(dc::exchange::detail::is_utf8("\xC0\x80"));
}

}  // namespace
