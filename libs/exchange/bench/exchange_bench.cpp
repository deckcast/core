// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/exchange/eac.hpp>
#include <deckcast/exchange/karma.hpp>
#include <deckcast/exchange/mp3tag.hpp>
#include <deckcast/exchange/playlist_file.hpp>
#include <deckcast/exchange/rekordbox.hpp>
#include <deckcast/exchange/sam_broadcaster.hpp>
#include <deckcast/exchange/serato.hpp>

#include <benchmark/benchmark.h>

#include <memory>
#include <string>
#include <vector>

using dc::s64;
using dc::usize;

namespace {

/// Gives a rekordbox collection with the number of tracks, each with a tempo and two cues.
std::string make_collection(int tracks) {
    std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<DJ_PLAYLISTS Version=\"1.0.0\"><COLLECTION>";
    for (int i = 0; i < tracks; ++i) {
        const std::string n = std::to_string(i);
        x += "<TRACK TrackID=\"" + n + "\" Name=\"Title " + n +
             "\" Artist=\"Artist\" Album=\"Album\" Genre=\"House\" " +
             "TotalTime=\"300\" AverageBpm=\"124.00\" Rating=\"153\" Location=\"file://localhost/music/" + n +
             ".mp3\"><TEMPO Inizio=\"0.050\" Bpm=\"124.00\" Metro=\"4/4\" Battito=\"1\"/>" +
             "<POSITION_MARK Name=\"\" Type=\"0\" Start=\"1.000\" Num=\"-1\"/>" +
             "<POSITION_MARK Name=\"\" Type=\"0\" Start=\"64.000\" Num=\"0\"/></TRACK>";
    }
    x += "</COLLECTION><PLAYLISTS><NODE Type=\"0\" Name=\"ROOT\"/></PLAYLISTS></DJ_PLAYLISTS>";
    return x;
}

/// Opens a library in memory.
std::unique_ptr<dc::library::Library> make_library() {
    return std::move(dc::library::Library::open(dc::db::Config{}, "bench")).value();
}

/// Measures the import of 1000 rekordbox tracks with their grids and cues into an empty library.
void BM_ImportRekordbox1000(benchmark::State& state) {
    const std::string xml = make_collection(1000);
    for (auto _ : state) {
        state.PauseTiming();
        auto lib = make_library();
        state.ResumeTiming();
        auto report = dc::exchange::import_rekordbox_xml_text(*lib, xml);
        benchmark::DoNotOptimize(report);
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_ImportRekordbox1000)->Unit(benchmark::kMillisecond);

/// Measures the export of 1000 tracks with their grids and cues.
void BM_ExportRekordbox1000(benchmark::State& state) {
    auto lib = make_library();
    (void)dc::exchange::import_rekordbox_xml_text(*lib, make_collection(1000));
    for (auto _ : state) {
        dc::exchange::Report report;
        auto xml = dc::exchange::export_rekordbox_xml_text(*lib, {}, report);
        benchmark::DoNotOptimize(xml);
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_ExportRekordbox1000)->Unit(benchmark::kMillisecond);

/// Measures the parse of a Serato database of 10000 tracks with eight fields each.
void BM_ParseSeratoDatabase(benchmark::State& state) {
    std::vector<dc::exchange::SeratoRecord> records;
    for (int i = 0; i < 10000; ++i) {
        dc::exchange::SeratoRecord track{"otrk", {}, 0, {}};
        for (const char* tag : {"pfil", "tsng", "tart", "talb", "tgen", "tlen", "tbpm", "tkey"}) {
            track.children.push_back({tag, "Some text " + std::to_string(i), 0, {}});
        }
        records.push_back(std::move(track));
    }
    const std::string bytes = dc::exchange::format_serato_records(records);
    for (auto _ : state) {
        auto parsed = dc::exchange::parse_serato_records(bytes);
        benchmark::DoNotOptimize(parsed);
    }
    state.SetItemsProcessed(state.iterations() * 10000);
}
BENCHMARK(BM_ParseSeratoDatabase)->Unit(benchmark::kMillisecond);

/// Measures the import of a SAM Broadcaster database of 1000 songs in 10 categories with 2000 plays.
void BM_ImportSam1000(benchmark::State& state) {
    auto sam = std::move(dc::db::Connection::open(dc::db::Config{})).value();
    (void)sam->execute(
        "CREATE TABLE songlist (ID INTEGER PRIMARY KEY, filename TEXT, duration INTEGER, artist TEXT, title TEXT, "
        "album TEXT, albumyear TEXT, genre TEXT, label TEXT, composer TEXT, ISRC TEXT, UPC TEXT, catalog TEXT, "
        "trackno INTEGER, info TEXT, bpm INTEGER, rating INTEGER, count_played INTEGER);"
        "CREATE TABLE category (ID INTEGER PRIMARY KEY, name TEXT, parentID INTEGER);"
        "CREATE TABLE categorylist (ID INTEGER PRIMARY KEY, songID INTEGER, categoryID INTEGER, sortID REAL);"
        "CREATE TABLE historylist (ID INTEGER PRIMARY KEY, songID INTEGER, filename TEXT, date_played TEXT);");
    {
        auto t = dc::db::Transaction::begin(*sam);
        for (s64 i = 1; i <= 1000; ++i) {
            (void)sam->run(
                "INSERT INTO songlist VALUES (?, ?, 200000, 'Artist', ?, 'Album', '2001', 'Pop', '', '', "
                "'', '', '', 1, '', 120, 3, 2)",
                {i, "D:\\Music\\" + std::to_string(i) + ".mp3", "Title " + std::to_string(i)});
            (void)sam->run("INSERT INTO categorylist (songID, categoryID, sortID) VALUES (?, ?, 0)", {i, i % 10 + 1});
            for (int p = 0; p < 2; ++p) {
                (void)sam->run("INSERT INTO historylist (songID, filename, date_played) VALUES (?, '', ?)",
                               {i, "2026-05-0" + std::to_string(p + 1) + " 10:00:00"});
            }
        }
        for (s64 c = 1; c <= 10; ++c) {
            (void)sam->run("INSERT INTO category VALUES (?, ?, 0)", {c, "Category " + std::to_string(c)});
        }
        (void)t.value().commit();
    }
    for (auto _ : state) {
        state.PauseTiming();
        auto lib = make_library();
        state.ResumeTiming();
        auto report = dc::exchange::import_sam_broadcaster(*lib, *sam);
        benchmark::DoNotOptimize(report);
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_ImportSam1000)->Unit(benchmark::kMillisecond);

/// Measures the parse and the import of a Karma table dump of 1000 songs in 10 categories with 2000
/// plays.
void BM_ImportKarma1000(benchmark::State& state) {
    std::string dump = "#TABLE\tMedia\tPath\tTitle\tArtist\tDiscID\tMediaCategory\n";
    for (int i = 0; i < 1000; ++i) {
        dump += "D:\\Karaoke\\" + std::to_string(i) + ".zip\tTitle " + std::to_string(i) + "\tArtist\tSC" +
                std::to_string(i) + "\tCategory " + std::to_string(i % 10) + "\n";
    }
    dump += "#TABLE\tSingerHistory\tTimeStamp\tSinger\tMediaPath\n";
    for (int i = 0; i < 2000; ++i) {
        dump += "2026-05-0" + std::to_string(i % 2 + 1) + "T21:00:00\tAnn\tD:\\Karaoke\\" + std::to_string(i / 2) +
                ".zip\n";
    }
    for (auto _ : state) {
        state.PauseTiming();
        auto lib = make_library();
        state.ResumeTiming();
        auto tables = dc::exchange::parse_karma_tables(dump);
        auto report = dc::exchange::import_karma(*lib, tables.value());
        benchmark::DoNotOptimize(report);
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_ImportKarma1000)->Unit(benchmark::kMillisecond);

/// Measures the parse of an Mp3tag CSV export of 5000 files.
void BM_ParseMp3tagCsv5000(benchmark::State& state) {
    std::vector<dc::library::Track> tracks(5000);
    for (int i = 0; i < 5000; ++i) {
        auto& t = tracks[static_cast<usize>(i)];
        t.path = "D:/Music/Album " + std::to_string(i / 10) + "/" + std::to_string(i) + ".mp3";
        t.title = "Title " + std::to_string(i);
        t.artist = "Artist";
        t.album = "Album " + std::to_string(i / 10);
        t.track_number = i % 10 + 1;
        t.date = "2001";
        t.length_ms = 215000;
    }
    const std::string csv = dc::exchange::format_mp3tag_csv(tracks);
    for (auto _ : state) {
        auto parsed = dc::exchange::parse_mp3tag_csv(csv);
        benchmark::DoNotOptimize(parsed);
    }
    state.SetItemsProcessed(state.iterations() * 5000);
}
BENCHMARK(BM_ParseMp3tagCsv5000)->Unit(benchmark::kMillisecond);

/// Measures the parse of an extraction log and a CUE sheet of 99 tracks, the most on a CD.
void BM_ParseEacRip99(benchmark::State& state) {
    std::string log =
        "Exact Audio Copy V1.6 from 23. October 2020\r\n\r\nEAC extraction logfile from 1. May 2026\r\n\r\n"
        "Band / Album\r\n\r\nUsed drive  : DRIVE\r\nRead offset correction : 6\r\n\r\n";
    dc::exchange::CueSheet sheet;
    sheet.performer = "Band";
    sheet.title = "Album";
    for (int i = 1; i <= 99; ++i) {
        const std::string name = std::to_string(i) + " - Title.wav";
        log += "Track " + std::to_string(i) + "\r\n\r\n     Filename C:\\Rips\\" + name +
               "\r\n\r\n     Peak level 98.0 %\r\n     Test CRC 1A2B3C4D\r\n     Copy CRC 1A2B3C4D\r\n"
               "     Accurately ripped (confidence 5)  [89ABCDEF]  (AR v2)\r\n     Copy OK\r\n\r\n";
        sheet.tracks.push_back({i, name, "Title " + std::to_string(i), "Band", "", "", 0});
    }
    const std::string cue = dc::exchange::format_cue_sheet(sheet);
    for (auto _ : state) {
        auto parsed_log = dc::exchange::parse_eac_log(log);
        auto parsed_cue = dc::exchange::parse_cue_sheet(cue);
        benchmark::DoNotOptimize(parsed_log);
        benchmark::DoNotOptimize(parsed_cue);
    }
    state.SetItemsProcessed(state.iterations() * 99);
}
BENCHMARK(BM_ParseEacRip99)->Unit(benchmark::kMicrosecond);

/// Measures the parse of an M3U8 playlist of 5000 entries.
void BM_ParseM3u5000(benchmark::State& state) {
    std::string text = "#EXTM3U\n";
    for (int i = 0; i < 5000; ++i) {
        text += "#EXTINF:300,Artist - Title " + std::to_string(i) + "\nmusic/" + std::to_string(i) + ".mp3\n";
    }
    for (auto _ : state) {
        auto parsed = dc::exchange::parse_playlist(text, dc::exchange::PlaylistFormat::m3u8, "/base");
        benchmark::DoNotOptimize(parsed);
    }
    state.SetItemsProcessed(state.iterations() * 5000);
}
BENCHMARK(BM_ParseM3u5000)->Unit(benchmark::kMillisecond);

}  // namespace
