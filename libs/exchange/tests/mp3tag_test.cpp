// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/exchange/mp3tag.hpp>

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "test_util.hpp"

namespace {

/// Converts ASCII text to UTF-16LE with a byte order mark, as the default export of Mp3tag writes.
std::string utf16le(std::string_view ascii) {
    std::string out = "\xFF\xFE";
    for (const char c : ascii) {
        out.push_back(c);
        out.push_back('\0');
    }
    return out;
}

/// Checks a file of the default "csv" export: UTF-16LE, a folder in Path and the name in Filename,
/// and the line at the end.
TEST(Mp3tag, ParseDefaultExport) {
    const std::string file = utf16le(
        "Title;Artist;Album;Track;Year;Length;Size;Last Modified;Path;Filename;\r\n"
        "One;Artist A;Album;1/12;1999;3:35;3456789;2026-05-01 10:00;D:\\Music\\Album\\;01 One.mp3;\r\n"
        "Two;Artist A;Album;2;1999;1:02:03;1;2026-05-01 10:00;D:\\Music\\Album\\;02 Two.flac;\r\n"
        "build on 01.05.2026 with Mp3tag v3.26 - the universal Tag Editor - https://www.mp3tag.de/en/\r\n");
    auto tracks = dc::exchange::parse_mp3tag_csv(file);
    ASSERT_TRUE(tracks.ok()) << tracks.error().message;
    ASSERT_EQ(tracks.value().size(), 2U);
    const auto& one = tracks.value()[0];
    EXPECT_EQ(dc::path_to_utf8(one.path), "D:/Music/Album/01 One.mp3");
    EXPECT_EQ(one.title, "One");
    EXPECT_EQ(one.track_number, 1);
    EXPECT_EQ(one.track_total, 12);
    EXPECT_EQ(one.date, "1999");
    EXPECT_EQ(one.length_ms, 215000);
    EXPECT_EQ(tracks.value()[1].length_ms, 3723000);
    EXPECT_FALSE(tracks.value()[1].track_total);
}

/// Checks quoted fields, a comma separator and the other column names.
TEST(Mp3tag, ParseQuotedComma) {
    const std::string file =
        "\xEF\xBB\xBFTITLE,ALBUMARTIST,DISCNUMBER,BPM,%_path%,PUBLISHER,INITIALKEY\n"
        "\"Hello, \"\"World\"\"\",\"Band\nTwo\",2/3,128.5,/music/a.mp3,Lbl,8A\n"
        ",,,,,,\n";
    auto tracks = dc::exchange::parse_mp3tag_csv(file);
    ASSERT_TRUE(tracks.ok()) << tracks.error().message;
    ASSERT_EQ(tracks.value().size(), 1U);
    const auto& t = tracks.value()[0];
    EXPECT_EQ(t.title, "Hello, \"World\"");
    EXPECT_EQ(t.album_artist, "Band\nTwo");
    EXPECT_EQ(t.disc_number, 2);
    EXPECT_EQ(t.disc_total, 3);
    ASSERT_TRUE(t.bpm);
    EXPECT_DOUBLE_EQ(*t.bpm, 128.5);
    EXPECT_EQ(t.label, "Lbl");
    EXPECT_EQ(t.key, "8A");

    EXPECT_FALSE(dc::exchange::parse_mp3tag_csv("Title;Artist\nA;B\n").ok());
    EXPECT_FALSE(dc::exchange::parse_mp3tag_csv("").ok());
}

/// Checks that tracks are the same after a write and a read, and that the template has the
/// columns of the file.
TEST(Mp3tag, RoundTrip) {
    std::vector<dc::library::Track> tracks(2);
    tracks[0].path = dc::path_from_utf8("D:/Music/a;b.mp3");
    tracks[0].title = "Semi; colon";
    tracks[0].artist = "Quote \"Q\"";
    tracks[0].album = "Album";
    tracks[0].album_artist = "Band";
    tracks[0].track_number = 3;
    tracks[0].track_total = 10;
    tracks[0].disc_number = 1;
    tracks[0].date = "2001-02-03";
    tracks[0].genre = "Pop";
    tracks[0].composer = "Comp";
    tracks[0].comment = "Line\nbreak";
    tracks[0].label = "Lbl";
    tracks[0].isrc = "USX1";
    tracks[0].catalog_number = "CAT1";
    tracks[0].barcode = "0123";
    tracks[0].key = "Am";
    tracks[0].bpm = 124.25;
    tracks[0].length_ms = 215000;
    tracks[1].path = dc::path_from_utf8("/music/b.flac");
    const std::string csv = dc::exchange::format_mp3tag_csv(tracks);
    EXPECT_NE(csv.find("D:\\Music\\a;b.mp3"), std::string::npos) << csv;
    auto back = dc::exchange::parse_mp3tag_csv(csv);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), tracks);

    const std::string_view mte = dc::exchange::mp3tag_export_template();
    const std::string header = csv.substr(3, csv.find('\r') - 3);
    EXPECT_NE(mte.find(header), std::string_view::npos) << header;
}

/// Checks the import into a library, an import of changed tags, and the export.
TEST(Mp3tag, ImportAndExport) {
    dc::exchange::test::TempFolder folder("mp3tag");
    const auto csv = folder.path() / "tags.csv";
    const auto write = [&](const std::string& text) {
        std::ofstream out(csv, std::ios::binary);
        out << text;
    };
    write("Title;Artist;Path\nOne;A;D:\\Music\\one.mp3\nTwo;B;D:\\Music\\two.mp3\n");
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    dc::exchange::ImportOptions options;
    options.path_prefixes.push_back({"D:/Music/", "/music/"});
    auto report = dc::exchange::import_mp3tag_csv(*lib, csv, options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks_added, 2);

    write("Title;Artist;Path\nOne (Edit);A;D:\\Music\\one.mp3\n");
    report = dc::exchange::import_mp3tag_csv(*lib, csv, options);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value().tracks_added, 0);
    EXPECT_EQ(report.value().tracks_updated, 1);
    auto one = lib->find_track_by_path("/music/one.mp3");
    ASSERT_TRUE(one.ok() && one.value());
    EXPECT_EQ(one.value()->title, "One (Edit)");

    auto ids = lib->track_ids();
    ASSERT_TRUE(ids.ok());
    dc::exchange::ExportOptions out;
    out.path_prefixes.push_back({"/music/", "D:/Music/"});
    const auto exported_file = folder.path() / "out.csv";
    auto exported = dc::exchange::export_mp3tag_csv(*lib, ids.value(), exported_file, out);
    ASSERT_TRUE(exported.ok()) << exported.error().message;
    EXPECT_EQ(exported.value().tracks_written, 2);
    std::ifstream in(exported_file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("One (Edit);A;;;;;;;;;;;;;;;;D:\\Music\\one.mp3"), std::string::npos) << text;
}

}  // namespace
