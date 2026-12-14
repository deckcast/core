// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/library.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/library/acoustid_mirror.hpp>
#include <deckcast/library/guest_drive.hpp>
#include <deckcast/library/track_match.hpp>
#include <deckcast/tags/tags.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

/// Words for the generated titles and artists.
constexpr const char* words[] = {"deep", "night", "acid",  "dub",   "sunrise", "groove", "echo",  "machine",
                                 "soul", "city",  "dream", "storm", "pulse",   "river",  "glass", "neon"};

/// Makes a generated track with two title words and one artist word.
dc::library::Track make_track(int i) {
    dc::library::Track t;
    t.path = "/music/" + std::to_string(i) + ".flac";
    t.title = std::string(words[i % 16]) + " " + words[(i / 16) % 16];
    t.artist = std::string("artist ") + words[(i / 256) % 16];
    t.genre = "Techno";
    t.bpm = 120.0 + i % 20;
    return t;
}

/// Opens a library in memory with n tracks.
std::unique_ptr<dc::library::Library> make_library(int n) {
    auto lib = std::move(dc::library::Library::open(dc::db::Config{})).value();
    auto t = dc::db::Transaction::begin(lib->connection());
    for (int i = 0; i < n; ++i) {
        (void)lib->add_track(make_track(i));
    }
    (void)t.value().commit();
    return lib;
}

/// Measures add_track() in one transaction, with the search index, as an import does.
void BM_AddTracks(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();
        auto lib = std::move(dc::library::Library::open(dc::db::Config{})).value();
        state.ResumeTiming();
        auto t = dc::db::Transaction::begin(lib->connection());
        for (int i = 0; i < 1000; ++i) {
            (void)lib->add_track(make_track(i));
        }
        (void)t.value().commit();
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_AddTracks);

/// Measures a two-word search in 20,000 tracks, as a user types it.
void BM_Search(benchmark::State& state) {
    auto lib = make_library(20000);
    for (auto _ : state) {
        auto r = lib->search("acid ni");
        benchmark::DoNotOptimize(r);
    }
}
BENCHMARK(BM_Search);

/// Measures find_track() by ID.
void BM_FindTrack(benchmark::State& state) {
    auto lib = make_library(20000);
    dc::library::TrackId id = 1;
    for (auto _ : state) {
        auto t = lib->find_track(id);
        benchmark::DoNotOptimize(t);
        id = id % 20000 + 1;
    }
}
BENCHMARK(BM_FindTrack);

/// Makes a play of one track in one program.
dc::library::PlayRecord play_of(std::string_view app, dc::library::TrackId track, dc::s64 at_ms) {
    dc::library::PlayRecord p;
    p.app = app;
    p.track = track;
    p.played_at_ms = at_ms;
    p.source = "deck1";
    return p;
}

/// Measures record_play(): the snapshot, the statistics of the program and the play log row, each
/// in its own transaction, as a program logs a play.
void BM_RecordPlay(benchmark::State& state) {
    auto lib = make_library(10000);
    dc::s64 at = 1;
    dc::library::TrackId track = 1;
    for (auto _ : state) {
        benchmark::DoNotOptimize(lib->record_play(play_of(dc::library::apps::air, track, at++)));
        track = track % 10000 + 1;
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_RecordPlay);

/// Fills a library of 10000 tracks with plays of four programs: plays_per_app plays each.
std::unique_ptr<dc::library::Library> make_played_library(int plays_per_app) {
    auto lib = make_library(10000);
    auto t = dc::db::Transaction::begin(lib->connection());
    constexpr std::string_view programs[] = {dc::library::apps::air, dc::library::apps::floor, dc::library::apps::vox,
                                             dc::library::apps::roll};
    for (int i = 0; i < plays_per_app; ++i) {
        for (const std::string_view app : programs) {
            (void)lib->record_play(play_of(app, i % 10000 + 1, i * 1000));
        }
    }
    (void)t.value().commit();
    return lib;
}

/// Measures history() of one program with a time lower bound: the start of Air, which reads its
/// last 6 hours of plays (about 100) from a log of 4 x 50000 plays.
void BM_HistorySince(benchmark::State& state) {
    auto lib = make_played_library(50000);
    const dc::s64 since = (50000 - 100) * 1000;
    const dc::library::HistoryQuery query{std::string(dc::library::apps::air), since, {}, 1000};
    for (auto _ : state) {
        benchmark::DoNotOptimize(lib->history(query));
    }
}
BENCHMARK(BM_HistorySince)->Unit(benchmark::kMicrosecond);

/// Measures play_stats() of one track in one program, from 4 x 50000 plays.
void BM_PlayStats(benchmark::State& state) {
    auto lib = make_played_library(50000);
    dc::library::TrackId track = 1;
    for (auto _ : state) {
        benchmark::DoNotOptimize(lib->play_stats(dc::library::apps::floor, track));
        track = track % 10000 + 1;
    }
}
BENCHMARK(BM_PlayStats);

/// Measures most_played() of one program: the 100 tracks with the most plays, from 4 x 50000 plays.
void BM_MostPlayed(benchmark::State& state) {
    auto lib = make_played_library(50000);
    for (auto _ : state) {
        benchmark::DoNotOptimize(lib->most_played(dc::library::apps::vox, 100));
    }
}
BENCHMARK(BM_MostPlayed)->Unit(benchmark::kMicrosecond);

}  // namespace

namespace {

/// Makes a guest drive in the temporary folder with n short tagged WAV files in 4 folders.
std::filesystem::path make_guest_drive(int n) {
    const auto root = std::filesystem::temp_directory_path() / ("dc_library_bench_guest_" + std::to_string(n));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.assign(441 * 2, 0.1F);
    for (int i = 0; i < n; ++i) {
        const auto folder = root / ("Folder " + std::to_string(i % 4));
        std::filesystem::create_directories(folder);
        const auto file = folder / ("Song " + std::to_string(i) + ".wav");
        (void)dc::formats::write_wav(file, audio, dc::formats::SampleFormat::int16);
        dc::tags::TrackTags tags;
        tags.title = make_track(i).title;
        tags.artist = make_track(i).artist;
        tags.bpm = 124.0;
        (void)dc::tags::write_tags(file, tags);
    }
    return root;
}

}  // namespace

/// Makes the catalog of a guest drive with 200 songs. The argument 1 reads the tags, 0 gives names only.
void BM_CatalogGuestDrive(benchmark::State& state) {
    const auto root = make_guest_drive(200);
    dc::library::GuestScanOptions options;
    options.read_tags = state.range(0) != 0;
    for (auto _ : state) {
        auto catalog = dc::library::catalog_guest_drive(root, options);
        benchmark::DoNotOptimize(catalog);
    }
    state.SetItemsProcessed(static_cast<dc::s64>(state.iterations()) * 200);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}
BENCHMARK(BM_CatalogGuestDrive)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Splits a long title with a remix, an edit and a featured artist into its parts.
void BM_ParseTitle(benchmark::State& state) {
    for (auto _ : state) {
        auto parts = dc::library::parse_title("Deep Night Groove (feat. Someone & Other) [DJ Name Remix] (Radio Edit)");
        benchmark::DoNotOptimize(parts);
    }
}
BENCHMARK(BM_ParseTitle);

/// Finds the matches of one guest song in two libraries of 10,000 tracks, by tags (no hashes), as the
/// guest drive panel does for each song.
void BM_MatchGuestSong(benchmark::State& state) {
    auto first = make_library(10000);
    auto second = make_library(10000);
    std::vector<dc::library::Library*> libraries{first.get(), second.get()};
    dc::library::MatchSource source;
    source.title = "Deep Night (Someone Remix)";
    source.artist = "artist deep";
    dc::library::MatchOptions options;
    options.compare_hashes = false;
    for (auto _ : state) {
        auto matches = dc::library::find_library_matches(libraries, source, options);
        benchmark::DoNotOptimize(matches);
    }
}
BENCHMARK(BM_MatchGuestSong)->Unit(benchmark::kMillisecond);

/// Gives fingerprint items from a seed, as Chromaprint gives for 2 minutes of sound.
std::vector<dc::u32> bench_items(dc::u32 seed, dc::usize count = 950) {
    std::vector<dc::u32> items(count);
    dc::u32 x = seed * 2654435761U + 1;
    for (auto& item : items) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        item = x;
    }
    return items;
}

/// Compares two fingerprints of 2 minutes over all offsets, as each sound check of a candidate does.
void BM_CompareFingerprints(benchmark::State& state) {
    const auto a = bench_items(1);
    auto b = bench_items(1);
    b.erase(b.begin(), b.begin() + 7);
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::library::compare_fingerprints(a, b));
    }
}
BENCHMARK(BM_CompareFingerprints)->Unit(benchmark::kMicrosecond);

/// Finds the fingerprint candidates of one song in a library with the argument number of fingerprints.
void BM_FingerprintCandidates(benchmark::State& state) {
    const auto count = static_cast<int>(state.range(0));
    auto lib = make_library(count);
    {
        auto t = dc::db::Transaction::begin(lib->connection());
        for (int i = 0; i < count; ++i) {
            dc::library::TrackFingerprint fp;
            fp.algorithm = 1;
            fp.item_ms = 124;
            fp.duration_ms = 120000;
            fp.items = bench_items(static_cast<dc::u32>(i + 1));
            (void)lib->set_fingerprint(i + 1, fp);
        }
        (void)t.value().commit();
    }
    const auto keys = dc::library::fingerprint_keys(bench_items(static_cast<dc::u32>(count / 2)), 1);
    for (auto _ : state) {
        benchmark::DoNotOptimize(lib->fingerprint_candidates(keys, 20));
    }
}
BENCHMARK(BM_FingerprintCandidates)->Arg(1000)->Arg(10000)->Unit(benchmark::kMillisecond);

/// Gives the lines of an AcoustID fingerprint update file with n fingerprints, from the ID first.
std::string mirror_lines(int first, int n) {
    std::string text;
    for (int id = first; id < first + n; ++id) {
        const auto items = bench_items(static_cast<dc::u32>(id));
        text += "{\"id\":" + std::to_string(id) + ",\"fingerprint\":[";
        for (dc::usize i = 0; i < items.size(); ++i) {
            text += (i == 0 ? "" : ",") + std::to_string(static_cast<dc::s32>(items[i]));
        }
        text += "],\"length\":120}\n";
    }
    return text;
}

/// Adds an AcoustID update file of 1,000 fingerprints to a copy, as the daily sync does (a day has
/// about 15,000).
void BM_MirrorApplyFingerprints(benchmark::State& state) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_bench_acoustid_apply";
    std::error_code stale;
    std::filesystem::remove_all(dir, stale);
    auto mirror = std::move(dc::library::AcoustIdMirror::open(dir)).value();
    const auto text = mirror_lines(1, 1000);
    int run = 0;
    for (auto _ : state) {
        dc::library::MirrorFile file;
        file.name = "run-" + std::to_string(run++) + "-fingerprint-update.jsonl.gz";
        file.table = dc::library::MirrorTable::fingerprint;
        benchmark::DoNotOptimize(mirror->apply_lines(file, text));
    }
    state.SetItemsProcessed(state.iterations() * 1000);
    mirror.reset();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
BENCHMARK(BM_MirrorApplyFingerprints)->Unit(benchmark::kMillisecond);

/// Names one song by its sound in a copy with 20,000 fingerprints.
void BM_MirrorIdentify(benchmark::State& state) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_bench_acoustid_identify";
    std::error_code stale;
    std::filesystem::remove_all(dir, stale);
    auto mirror = std::move(dc::library::AcoustIdMirror::open(dir)).value();
    for (int part = 0; part < 20; ++part) {
        dc::library::MirrorFile file;
        file.name = "part-" + std::to_string(part) + "-fingerprint-update.jsonl.gz";
        file.table = dc::library::MirrorTable::fingerprint;
        (void)mirror->apply_lines(file, mirror_lines(part * 1000 + 1, 1000));
    }
    auto query = bench_items(12345);
    query.erase(query.begin(), query.begin() + 30);
    for (auto _ : state) {
        benchmark::DoNotOptimize(mirror->identify(query));
    }
    mirror.reset();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
BENCHMARK(BM_MirrorIdentify)->Unit(benchmark::kMillisecond);
