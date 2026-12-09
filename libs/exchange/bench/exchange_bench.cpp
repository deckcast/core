// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/exchange/playlist_file.hpp>
#include <deckcast/exchange/rekordbox.hpp>
#include <deckcast/exchange/serato.hpp>

#include <benchmark/benchmark.h>

#include <memory>
#include <string>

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
