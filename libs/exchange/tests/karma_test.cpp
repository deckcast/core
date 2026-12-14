// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/exchange/karma.hpp>

#include <gtest/gtest.h>

#include <ctime>
#include <fstream>
#include <string>
#include <vector>

#include "test_util.hpp"

using dc::s64;

namespace {

/// A table dump as karma_export_script() writes it, with CRLF line ends.
constexpr std::string_view sample_dump =
    "#TABLE\tMediaCategories\tMediaCategory\r\n"
    "Karaoke\r\n"
    "Filler\r\n"
    "#TABLE\tMedia\tID\tPath\tTitle\tArtist\tDiscID\tMediaCategory\r\n"
    "1\tD:\\Karaoke\\SC8123-05.zip\tSong One\tSinger A\tSC8123-05\tKaraoke\r\n"
    "2\tD:\\Filler\\chill.mp3\tChill\tBand B\t\tFiller\r\n"
    "3\t\tNo path\t\t\t\r\n"
    "#TABLE\tSingers\tSinger\tFirstName\r\n"
    "Ann\tAnn\r\n"
    "#TABLE\tSingerHistory\tTimeStamp\tSinger\tMediaPath\tPitch\tTempo\r\n"
    "2026-05-01T21:00:00\tAnn\tD:\\Karaoke\\SC8123-05.zip\t-2\t0\r\n"
    "2026-05-01T21:30:00\tAnn\tD:\\Gone\\x.zip\t0\t0\r\n"
    "#TABLE\tFillerHistory\tTimeStamp\tMediaPath\r\n"
    "2026-05-01T20:55:00\tD:\\Filler\\chill.mp3\r\n";

/// Gives ms since 1970 of a local time on 1 May 2026, as the importer computes it.
s64 local_ms(int h, int m) {
    std::tm tm{};
    tm.tm_year = 2026 - 1900;
    tm.tm_mon = 4;
    tm.tm_mday = 1;
    tm.tm_hour = h;
    tm.tm_min = m;
    tm.tm_isdst = -1;
    return static_cast<s64>(std::mktime(&tm)) * 1000;
}

/// Checks that the dump gives each table with its rows and columns.
TEST(Karma, ParseTables) {
    auto tables = dc::exchange::parse_karma_tables(sample_dump);
    ASSERT_TRUE(tables.ok()) << tables.error().message;
    ASSERT_EQ(tables.value().size(), 5U);
    const auto& media = tables.value().at("Media");
    ASSERT_EQ(media.size(), 3U);
    EXPECT_EQ(media[0].at("Path"), "D:\\Karaoke\\SC8123-05.zip");
    EXPECT_EQ(media[1].at("DiscID"), "");
    EXPECT_EQ(media[2].at("MediaCategory"), "");
    EXPECT_EQ(tables.value().at("MediaCategories").size(), 2U);

    EXPECT_FALSE(dc::exchange::parse_karma_tables("Path\tTitle\n").ok());
    auto empty = dc::exchange::parse_karma_tables("\xEF\xBB\xBF");
    ASSERT_TRUE(empty.ok());
    EXPECT_TRUE(empty.value().empty());
}

/// Checks the import of the songs, the categories and the history, and a second import.
TEST(Karma, Import) {
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    auto tables = dc::exchange::parse_karma_tables(sample_dump);
    ASSERT_TRUE(tables.ok());
    dc::exchange::ImportOptions options;
    options.path_prefixes.push_back({"D:/", "/shows/"});

    auto report = dc::exchange::import_karma(*lib, tables.value(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks_added, 2);
    EXPECT_EQ(report.value().crates, 2);

    auto song = lib->find_track_by_path("/shows/Karaoke/SC8123-05.zip");
    ASSERT_TRUE(song.ok() && song.value());
    EXPECT_EQ(song.value()->title, "Song One");
    EXPECT_EQ(song.value()->artist, "Singer A");
    EXPECT_EQ(song.value()->catalog_number, "SC8123-05");
    EXPECT_EQ(lib->play_stats(dc::library::apps::vox, song.value()->id).value().play_count, 1);
    EXPECT_EQ(lib->play_stats(dc::library::apps::floor, song.value()->id).value().play_count, 0);

    auto crates = lib->crates();
    ASSERT_TRUE(crates.ok());
    ASSERT_EQ(crates.value().size(), 2U);
    for (const auto& c : crates.value()) {
        auto tracks = lib->crate_tracks(c.id);
        ASSERT_TRUE(tracks.ok());
        EXPECT_EQ(tracks.value().size(), 1U) << c.name;
    }

    const dc::library::HistoryQuery vox{std::string(dc::library::apps::vox), {}, {}, 100};
    auto history = lib->history(vox);
    ASSERT_TRUE(history.ok());
    ASSERT_EQ(history.value().size(), 2U);
    EXPECT_EQ(history.value()[0].played_at_ms, local_ms(21, 0));
    EXPECT_EQ(history.value()[0].source, "karma");
    EXPECT_EQ(history.value()[1].played_at_ms, local_ms(20, 55));

    auto again = dc::exchange::import_karma(*lib, tables.value(), options);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value().tracks_added, 0);
    EXPECT_EQ(again.value().crates, 0);
    EXPECT_EQ(lib->history(vox).value().size(), 2U);

    EXPECT_FALSE(dc::exchange::import_karma(*lib, dc::exchange::KarmaTables{}).ok());
}

/// Checks that a playlist is the same after a write and a read, and that a DataSet file with an
/// inline schema and empty elements is read in the order of Place.
TEST(Karma, PlaylistRoundTrip) {
    std::vector<dc::exchange::KarmaPlaylistItem> items(2);
    items[0] = {"Ann", "C:\\m\\x.zip", "Rock & Roll", "A <B>", "SC1-01", 215.5, true, -2.0, 5.0, 1.5, 200.0};
    items[1].path = "C:\\m\\y.mp3";
    items[1].title = "Y";
    const std::string xml = dc::exchange::format_karma_playlist(items);
    EXPECT_NE(xml.find("<TimeMS>03:35</TimeMS>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("standalone=\"yes\""), std::string::npos);
    auto back = dc::exchange::parse_karma_playlist(xml);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), items);

    const std::string dataset =
        "<dsShow><xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"dtPlayList\"/>"
        "</xs:schema><dtPlayList><Place>2</Place><Singer /><Path>b.mp3</Path><Title>B</Title></dtPlayList>"
        "<dtPlayList><Place>1</Place><Singer>Zed</Singer><Path>a.mp3</Path><Title>A</Title></dtPlayList>"
        "<dtPlayList><Place>3</Place><Path /></dtPlayList></dsShow>";
    auto parsed = dc::exchange::parse_karma_playlist(dataset);
    ASSERT_TRUE(parsed.ok());
    ASSERT_EQ(parsed.value().size(), 2U);
    EXPECT_EQ(parsed.value()[0].title, "A");
    EXPECT_EQ(parsed.value()[0].singer, "Zed");
    EXPECT_EQ(parsed.value()[1].title, "B");

    EXPECT_FALSE(dc::exchange::parse_karma_playlist("<dsShow>").ok());
}

/// Checks the import of a .kpl file into a playlist, and the export back to a .kpl file.
TEST(Karma, ImportAndExportPlaylist) {
    dc::exchange::test::TempFolder folder("karma_playlist");
    std::vector<dc::exchange::KarmaPlaylistItem> items(2);
    items[0].path = "D:\\Karaoke\\one.zip";
    items[0].title = "One";
    items[0].disc_id = "SC1-01";
    items[0].time_s = 200.0;
    items[1].path = "D:\\Karaoke\\two.zip";
    items[1].title = "Two";
    {
        std::ofstream out(folder.path() / "Friday Show.kpl", std::ios::binary);
        out << dc::exchange::format_karma_playlist(items);
    }
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    dc::exchange::ImportOptions in;
    in.path_prefixes.push_back({"D:/", "/shows/"});
    dc::exchange::Report report;
    auto playlist = dc::exchange::import_karma_playlist(*lib, folder.path() / "Friday Show.kpl", in, report);
    ASSERT_TRUE(playlist.ok()) << playlist.error().message;
    EXPECT_EQ(report.tracks_added, 2);
    EXPECT_EQ(report.playlists, 1);
    EXPECT_EQ(lib->playlists().value().at(0).name, "Friday Show");
    auto one = lib->find_track_by_path("/shows/Karaoke/one.zip");
    ASSERT_TRUE(one.ok() && one.value());
    EXPECT_EQ(one.value()->length_ms, 200000);
    EXPECT_EQ(one.value()->catalog_number, "SC1-01");

    dc::exchange::ExportOptions out;
    out.path_prefixes.push_back({"/shows/", "D:/"});
    auto exported = dc::exchange::export_karma_playlist(*lib, playlist.value(), folder.path() / "out.kpl", out);
    ASSERT_TRUE(exported.ok()) << exported.error().message;
    EXPECT_EQ(exported.value().tracks_written, 2);
    std::ifstream file(folder.path() / "out.kpl", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto back = dc::exchange::parse_karma_playlist(text);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value(), items);
}

/// Checks that only Windows can read KDB.mdb, and that a missing file gives an error.
TEST(Karma, ReadDatabase) {
    auto read = dc::exchange::read_karma_database("missing/KDB.mdb");
    EXPECT_FALSE(read.ok());
#if !defined(_WIN32)
    EXPECT_EQ(read.error().code, dc::ErrorCode::unsupported);
#endif
    EXPECT_NE(dc::exchange::karma_export_script().find("#TABLE"), std::string_view::npos);
}

}  // namespace
