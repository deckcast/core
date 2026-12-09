// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/exchange/serato.hpp>

#include <gtest/gtest.h>

#include "common.hpp"
#include "test_util.hpp"

namespace {

using dc::exchange::SeratoRecord;

/// Gives a text record.
SeratoRecord text(const char* tag, const std::string& value) {
    return SeratoRecord{tag, value, 0, {}};
}

/// Checks that records of each type go to bytes and back, with text outside the BMP.
TEST(Serato, RecordsRoundTrip) {
    const std::vector<SeratoRecord> records = {
        text("vrsn", "2.0/Serato Scratch LIVE Database"),
        SeratoRecord{
            "otrk",
            {},
            0,
            {text("pfil", "Music/\xF0\x9F\x8E\xB5 Bj\xC3\xB6rk.mp3"), SeratoRecord{"uadd", {}, 1700000000U, {}},
             SeratoRecord{"bmis", {}, 1, {}}, SeratoRecord{"sbav", {}, 513, {}}}},
    };
    const std::string bytes = dc::exchange::format_serato_records(records);
    EXPECT_EQ(bytes.substr(0, 4), "vrsn");
    EXPECT_EQ(bytes[8], '\0');  // UTF-16BE: the high byte of "2" is 0.
    auto back = dc::exchange::parse_serato_records(bytes);
    ASSERT_TRUE(back.ok()) << back.error().message;
    ASSERT_EQ(back.value().size(), 2U);
    EXPECT_EQ(back.value()[0].text, records[0].text);
    const auto& track = back.value()[1].children;
    ASSERT_EQ(track.size(), 4U);
    EXPECT_EQ(track[0].text, records[1].children[0].text);
    EXPECT_EQ(track[1].number, 1700000000U);
    EXPECT_EQ(track[2].number, 1U);
    EXPECT_EQ(track[3].number, 513U);
}

/// Checks that a cut file gives a parse error.
TEST(Serato, CutFile) {
    std::string bytes = dc::exchange::format_serato_records({text("tsng", "Hello")});
    bytes.pop_back();
    EXPECT_EQ(dc::exchange::parse_serato_records(bytes).error().code, dc::ErrorCode::parse);
    EXPECT_EQ(dc::exchange::parse_serato_records("abc").error().code, dc::ErrorCode::parse);
}

/// Makes a Serato folder with a database of two tracks and two crates, one a sub-crate.
void make_serato_folder(const std::filesystem::path& folder) {
    std::vector<SeratoRecord> db = {text("vrsn", "2.0/Serato Scratch LIVE Database")};
    db.push_back({"otrk",
                  {},
                  0,
                  {text("ttyp", "mp3"), text("pfil", "Users/dj/Music/a.mp3"), text("tsng", "Alpha"),
                   text("tart", "Artist"), text("talb", "Album"), text("tgen", "Techno"), text("tlen", "03:20.50"),
                   text("tbit", "320.0kbps"), text("tsmp", "44.1k"), text("tbpm", "130.00"), text("tkey", "Am"),
                   SeratoRecord{"uadd", {}, 1700000000U, {}}}});
    db.push_back({"otrk", {}, 0, {text("pfil", "Users/dj/Music/b.flac"), text("tsng", "Beta")}});
    ASSERT_TRUE(dc::exchange::detail::write_file(folder / "database V2", dc::exchange::format_serato_records(db)).ok());
    const auto crate = [](std::vector<std::string> entries) {
        std::vector<SeratoRecord> r = {text("vrsn", "1.0/Serato ScratchLive Crate")};
        for (const auto& e : entries) {
            r.push_back({"otrk", {}, 0, {text("ptrk", e)}});
        }
        return dc::exchange::format_serato_records(r);
    };
    ASSERT_TRUE(
        dc::exchange::detail::write_file(folder / "Subcrates" / "Techno.crate", crate({"Users/dj/Music/a.mp3"})).ok());
    ASSERT_TRUE(dc::exchange::detail::write_file(folder / "Subcrates" / "Techno%%Peak.crate",
                                                 crate({"Users/dj/Music/b.flac", "Users/dj/Music/new.wav"}))
                    .ok());
}

/// Checks the import of the tracks and crates, and that a second import reuses the crates.
TEST(Serato, Import) {
    dc::exchange::test::TempFolder folder("serato_import");
    const auto serato = folder.path() / "_Serato_";
    make_serato_folder(serato);
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    auto report = dc::exchange::import_serato(*lib, serato, {}, std::filesystem::path("/"));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks_added, 3);
    EXPECT_EQ(report.value().crates, 2);

    auto a = lib->find_track_by_path("/Users/dj/Music/a.mp3").value();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->title, "Alpha");
    EXPECT_EQ(a->genre, "Techno");
    EXPECT_EQ(a->length_ms, 200500);
    EXPECT_EQ(a->bitrate_kbps, 320);
    EXPECT_EQ(a->sample_rate, 44100);
    EXPECT_EQ(a->bpm, 130.0);
    EXPECT_EQ(a->key, "Am");
    EXPECT_EQ(a->date_added_ms, 1700000000000);

    auto crates = lib->crates().value();
    ASSERT_EQ(crates.size(), 2U);
    const auto& peak = crates[0].name == "Peak" ? crates[0] : crates[1];
    const auto& techno = crates[0].name == "Techno" ? crates[0] : crates[1];
    EXPECT_EQ(peak.parent, techno.id);
    EXPECT_EQ(lib->crate_tracks(peak.id).value().size(), 2U);

    auto again = dc::exchange::import_serato(*lib, serato, {}, std::filesystem::path("/"));
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().crates, 0);
    EXPECT_EQ(lib->crates().value().size(), 2U);
}

/// Checks that exported crates import again with the same tracks, and that a track on a different
/// drive is left out with a warning.
TEST(Serato, ExportCrates) {
    dc::exchange::test::TempFolder folder("serato_export");
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    const auto add = [&](const char* path) {
        dc::library::Track t;
        t.path = path;
        return lib->add_track(t).value();
    };
    const auto a = add("/Volumes/USB/Music/a.mp3");
    const auto b = add("/Volumes/USB/Music/b.mp3");
    const auto other = add("/home/x.mp3");
    const auto top = lib->create_crate("Warm up").value();
    const auto child = lib->create_crate("Slow", top).value();
    const dc::library::TrackId ta[] = {a};
    const dc::library::TrackId tb[] = {b, other};
    ASSERT_TRUE(lib->add_to_crate(top, ta).ok());
    ASSERT_TRUE(lib->add_to_crate(child, tb).ok());
    const auto list = lib->create_playlist("Set").value();
    ASSERT_TRUE(lib->insert_into_playlist(list, tb).ok());

    const auto serato = folder.path() / "_Serato_";
    auto report = dc::exchange::export_serato_crates(*lib, serato, {}, true, std::filesystem::path("/Volumes/USB"));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().crates, 2);
    EXPECT_EQ(report.value().playlists, 1);
    EXPECT_EQ(report.value().warnings.size(), 2U);
    EXPECT_TRUE(std::filesystem::exists(serato / "Subcrates" / "Warm up%%Slow.crate"));

    auto bytes = dc::exchange::detail::read_file(serato / "Subcrates" / "Warm up%%Slow.crate");
    ASSERT_TRUE(bytes.ok());
    auto records = dc::exchange::parse_serato_records(bytes.value());
    ASSERT_TRUE(records.ok());
    EXPECT_EQ(records.value()[0].text, "1.0/Serato ScratchLive Crate");
    EXPECT_EQ(records.value().back().children.at(0).text, "Music/b.mp3");

    auto copy = dc::exchange::test::open_library();
    ASSERT_TRUE(copy);
    auto imported = dc::exchange::import_serato(*copy, serato, {}, std::filesystem::path("/Volumes/USB"));
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    EXPECT_EQ(copy->crates().value().size(), 3U);  // Warm up, Slow and Set.
    EXPECT_TRUE(copy->find_track_by_path("/Volumes/USB/Music/b.mp3").value().has_value());
}

}  // namespace
