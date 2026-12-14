// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/exchange/rekordbox.hpp>

#include <gtest/gtest.h>

#include "test_util.hpp"

namespace {

using dc::library::CueKind;

/// A small collection as rekordbox 6 writes it: two tracks, a folder with a playlist by TrackID and
/// a playlist by location.
constexpr std::string_view sample = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<DJ_PLAYLISTS Version="1.0.0">
  <PRODUCT Name="rekordbox" Version="6.8.5" Company="AlphaTheta"/>
  <COLLECTION Entries="2">
    <TRACK TrackID="11" Name="Sunrise &amp; Co" Artist="DJ A" Composer="C" Album="LP" Grouping="G" Genre="House"
           Kind="MP3 File" Size="8000000" TotalTime="245" DiscNumber="1" TrackNumber="3" Year="2019"
           AverageBpm="124.00" DateAdded="2024-02-29" BitRate="320" SampleRate="44100" Comments="nice"
           PlayCount="7" Rating="204" Location="file://localhost/C:/Music/Sunrise%20Co.mp3" Remixer=""
           Tonality="8A" Label="Lbl" Mix="" Colour="0xFF007F">
      <TEMPO Inizio="0.025" Bpm="124.00" Metro="4/4" Battito="1"/>
      <TEMPO Inizio="120.025" Bpm="125.50" Metro="4/4" Battito="3"/>
      <POSITION_MARK Name="Intro" Type="0" Start="0.025" Num="-1"/>
      <POSITION_MARK Name="Drop" Type="0" Start="64.100" Num="0" Red="40" Green="226" Blue="20"/>
      <POSITION_MARK Name="" Type="4" Start="32.000" End="40.000" Num="1"/>
      <POSITION_MARK Name="" Type="4" Start="200.000" End="208.000" Num="-1"/>
    </TRACK>
    <TRACK TrackID="12" Name="Night" Artist="DJ B" Album="" Genre="" TotalTime="300" AverageBpm="0.00"
           Rating="0" Location="file://localhost/C:/Music/Night.flac"/>
  </COLLECTION>
  <PLAYLISTS>
    <NODE Type="0" Name="ROOT" Count="2">
      <NODE Name="Gigs" Type="0" Count="1">
        <NODE Name="Friday" Type="1" KeyType="0" Entries="3">
          <TRACK Key="12"/>
          <TRACK Key="11"/>
          <TRACK Key="99"/>
        </NODE>
      </NODE>
      <NODE Name="By location" Type="1" KeyType="1" Entries="1">
        <TRACK Key="file://localhost/C:/Music/Night.flac"/>
      </NODE>
    </NODE>
  </PLAYLISTS>
</DJ_PLAYLISTS>
)xml";

/// The path map of the tests: the Windows music folder of the sample.
dc::exchange::ImportOptions options() {
    dc::exchange::ImportOptions o;
    o.path_prefixes.push_back({"C:/Music/", "/music/"});
    return o;
}

/// Checks the tracks, beat grid, cues and playlists of an import.
TEST(Rekordbox, Import) {
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    auto report = dc::exchange::import_rekordbox_xml_text(*lib, sample, options());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks_added, 2);
    EXPECT_EQ(report.value().playlists, 3);
    EXPECT_EQ(report.value().cue_tracks, 1);
    ASSERT_EQ(report.value().warnings.size(), 1U);  // The unknown track 99.

    auto t = lib->find_track_by_path("/music/Sunrise Co.mp3").value();
    ASSERT_TRUE(t);
    EXPECT_EQ(t->title, "Sunrise & Co");
    EXPECT_EQ(t->artist, "DJ A");
    EXPECT_EQ(t->composer, "C");
    EXPECT_EQ(t->grouping, "G");
    EXPECT_EQ(t->genre, "House");
    EXPECT_EQ(t->length_ms, 245000);
    EXPECT_EQ(t->track_number, 3);
    EXPECT_EQ(t->disc_number, 1);
    EXPECT_EQ(t->date, "2019");
    EXPECT_EQ(t->bpm, 124.0);
    EXPECT_EQ(t->bitrate_kbps, 320);
    EXPECT_EQ(t->sample_rate, 44100);
    EXPECT_EQ(t->comment, "nice");
    EXPECT_EQ(lib->play_stats(dc::library::apps::floor, t->id).value().play_count, 7);
    EXPECT_EQ(lib->play_stats(dc::library::apps::air, t->id).value().play_count, 0);
    EXPECT_EQ(t->rating, 4);
    EXPECT_EQ(t->key, "8A");
    EXPECT_EQ(t->label, "Lbl");
    EXPECT_EQ(t->color, 0xFF007FU);
    EXPECT_EQ(t->file_size, 8000000);
    EXPECT_EQ(t->date_added_ms, 1709164800000);  // 2024-02-29 00:00 UTC.

    auto grid = lib->beat_grid(t->id).value();
    ASSERT_EQ(grid.size(), 2U);
    EXPECT_DOUBLE_EQ(grid[0].position_ms, 25.0);
    EXPECT_DOUBLE_EQ(grid[1].bpm, 125.5);
    EXPECT_EQ(grid[1].beat_in_bar, 3);

    auto cues = lib->cues(t->id).value();
    ASSERT_EQ(cues.size(), 4U);
    EXPECT_EQ(cues[0].kind, CueKind::memory);
    EXPECT_EQ(cues[0].name, "Intro");
    EXPECT_EQ(cues[1].kind, CueKind::loop);
    EXPECT_EQ(cues[1].slot, 1);
    EXPECT_DOUBLE_EQ(cues[1].end_ms.value(), 40000.0);
    EXPECT_EQ(cues[2].kind, CueKind::hot);
    EXPECT_EQ(cues[2].slot, 0);
    EXPECT_EQ(cues[2].color, 0x28E214U);
    EXPECT_EQ(cues[3].kind, CueKind::loop);
    EXPECT_EQ(cues[3].slot, -1);

    auto lists = lib->playlists().value();
    ASSERT_EQ(lists.size(), 3U);
    const auto find = [&](std::string_view name) {
        for (const auto& p : lists) {
            if (p.name == name) {
                return p;
            }
        }
        return dc::library::Playlist{};
    };
    EXPECT_TRUE(find("Gigs").is_folder);
    EXPECT_EQ(find("Friday").parent, find("Gigs").id);
    auto friday = lib->playlist_tracks(find("Friday").id).value();
    ASSERT_EQ(friday.size(), 2U);
    EXPECT_EQ(friday[1], t->id);
    EXPECT_EQ(lib->playlist_tracks(find("By location").id).value().size(), 1U);
}

/// Checks that a second import updates the tracks and does not add them again, and that
/// update_existing false keeps the library data.
TEST(Rekordbox, ImportAgain) {
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    ASSERT_TRUE(dc::exchange::import_rekordbox_xml_text(*lib, sample, options()).ok());
    auto t = *lib->find_track_by_path("/music/Night.flac").value();
    t.title = "Changed here";
    ASSERT_TRUE(lib->update_track(t).ok());

    auto keep = options();
    keep.update_existing = false;
    auto kept = dc::exchange::import_rekordbox_xml_text(*lib, sample, keep);
    ASSERT_TRUE(kept.ok());
    EXPECT_EQ(kept.value().tracks_added, 0);
    EXPECT_EQ(kept.value().tracks_updated, 0);
    EXPECT_EQ(lib->find_track(t.id).value()->title, "Changed here");

    auto again = dc::exchange::import_rekordbox_xml_text(*lib, sample, options());
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().tracks_added, 0);
    EXPECT_EQ(again.value().tracks_updated, 1);
    EXPECT_EQ(lib->find_track(t.id).value()->title, "Night");
    EXPECT_EQ(lib->track_count().value(), 2);
}

/// Checks that an export imports again with the same tracks, cues, grid and playlists.
TEST(Rekordbox, ExportRoundTrip) {
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    ASSERT_TRUE(dc::exchange::import_rekordbox_xml_text(*lib, sample, options()).ok());
    dc::exchange::Report report;
    auto xml = dc::exchange::export_rekordbox_xml_text(*lib, {}, report);
    ASSERT_TRUE(xml.ok()) << xml.error().message;
    EXPECT_EQ(report.tracks_written, 2);
    EXPECT_EQ(report.playlists, 3);
    EXPECT_NE(xml.value().find("Location=\"file://localhost/music/Sunrise%20Co.mp3\""), std::string::npos);
    EXPECT_NE(xml.value().find("Rating=\"204\""), std::string::npos);
    EXPECT_NE(xml.value().find("Colour=\"0xFF007F\""), std::string::npos);

    auto copy = dc::exchange::test::open_library();
    ASSERT_TRUE(copy);
    auto imported = dc::exchange::import_rekordbox_xml_text(*copy, xml.value());
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    EXPECT_TRUE(imported.value().warnings.empty());
    const auto ids = lib->track_ids().value();
    for (const auto id : ids) {
        auto a = *lib->find_track(id).value();
        auto b = *copy->find_track_by_path(a.path).value();
        EXPECT_EQ(a.title, b.title);
        EXPECT_EQ(a.rating, b.rating);
        EXPECT_EQ(a.color, b.color);
        EXPECT_EQ(a.length_ms, b.length_ms);
        EXPECT_EQ(a.date_added_ms / 86400000, b.date_added_ms / 86400000);  // The format keeps the day.
        EXPECT_EQ(lib->cues(a.id).value(), copy->cues(b.id).value());
        EXPECT_EQ(lib->beat_grid(a.id).value(), copy->beat_grid(b.id).value());
    }
    auto lists = copy->playlists().value();
    EXPECT_EQ(lists.size(), 3U);
}

/// Checks the errors of bad documents.
TEST(Rekordbox, Errors) {
    auto lib = dc::exchange::test::open_library();
    ASSERT_TRUE(lib);
    EXPECT_EQ(dc::exchange::import_rekordbox_xml_text(*lib, "<x").error().code, dc::ErrorCode::parse);
    EXPECT_EQ(dc::exchange::import_rekordbox_xml_text(*lib, "<OTHER/>").error().code, dc::ErrorCode::parse);
    EXPECT_EQ(dc::exchange::import_rekordbox_xml(*lib, "/no/such/file.xml").error().code, dc::ErrorCode::not_found);
    EXPECT_EQ(lib->track_count().value(), 0);
}

}  // namespace
