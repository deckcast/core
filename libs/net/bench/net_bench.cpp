// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/net/acoustid.hpp>
#include <deckcast/net/discogs.hpp>
#include <deckcast/net/lyrics.hpp>
#include <deckcast/net/metadata.hpp>
#include <deckcast/net/musicbrainz.hpp>

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

#include "service_records.hpp"

using dc::s32;
using dc::s64;

namespace {

/// Makes a TOC of 20 tracks of 3 to 5 minutes.
dc::net::DiscToc make_toc() {
    dc::net::DiscToc toc;
    s32 sector = 150;
    for (int i = 0; i < 20; ++i) {
        toc.offsets.push_back(sector);
        sector += (180 + (i * 37) % 120) * 75;
    }
    toc.leadout = sector;
    return toc;
}

/// Makes the JSON of a MusicBrainz release with 2 media of 20 tracks each.
std::string make_musicbrainz_json() {
    std::string json = R"({"id":"r","title":"T","artist-credit":[{"name":"A","joinphrase":""}],"media":[)";
    for (int m = 1; m <= 2; ++m) {
        json += m > 1 ? "," : "";
        json += R"({"position":)" + std::to_string(m) + R"(,"format":"CD","discs":[{"id":"x"}],"tracks":[)";
        for (int t = 1; t <= 20; ++t) {
            json += t > 1 ? "," : "";
            json += R"({"position":)" + std::to_string(t) + R"(,"number":")" + std::to_string(t) +
                    R"(","title":"Track title","length":200000,"artist-credit":[{"name":"A","joinphrase":""}],)"
                    R"("recording":{"id":"00000000-0000-0000-0000-000000000000","isrcs":["GBAAA0000001"]}})";
        }
        json += "]}";
    }
    return json + "]}";
}

/// Calculates the MusicBrainz disc ID of a 20-track CD.
void BM_DiscId(benchmark::State& state) {
    const auto toc = make_toc();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::net::musicbrainz_disc_id(toc));
    }
}
BENCHMARK(BM_DiscId);

/// Reads a MusicBrainz release of 40 tracks.
void BM_ParseMusicBrainzRelease(benchmark::State& state) {
    const auto json = make_musicbrainz_json();
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::net::parse_musicbrainz_release(json));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(json.size()));
}
BENCHMARK(BM_ParseMusicBrainzRelease);

/// Ranks 25 releases of 2 media each against a TOC.
void BM_RankReleases(benchmark::State& state) {
    const auto toc = make_toc();
    const auto release = dc::net::parse_musicbrainz_release(make_musicbrainz_json()).value();
    const std::vector<dc::net::ReleaseInfo> releases(25, release);
    for (auto _ : state) {
        auto copy = releases;
        dc::net::rank_releases(copy, toc);
        benchmark::DoNotOptimize(copy.data());
    }
}
BENCHMARK(BM_RankReleases);

/// Reads synchronized lyrics of 200 lines.
void BM_ParseLrc(benchmark::State& state) {
    std::string lrc = "[ar:Artist]\n[ti:Title]\n";
    for (int i = 0; i < 200; ++i) {
        lrc += "[0" + std::to_string(i / 60 % 10) + ":" + (i % 60 < 10 ? "0" : "") + std::to_string(i % 60) +
               ".50] A line of lyrics text\n";
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::net::parse_lrc(lrc));
    }
}
BENCHMARK(BM_ParseLrc);

/// Reads an AcoustID lookup with 10 results of 5 recordings each, as a guest song can give.
void BM_ParseAcoustIdLookup(benchmark::State& state) {
    std::string text = "{\"status\":\"ok\",\"results\":[";
    for (int r = 0; r < 10; ++r) {
        text += (r == 0 ? "" : ",") + std::string("{\"id\":\"id-") + std::to_string(r) +
                "\",\"score\":0.9,\"recordings\":[";
        for (int c = 0; c < 5; ++c) {
            text += (c == 0 ? "" : ",") + std::string("{\"id\":\"rec-") + std::to_string(c) +
                    "\",\"title\":\"Deep Night\",\"duration\":201,\"artists\":[{\"name\":\"Night Owl\"}],"
                    "\"releasegroups\":[{\"title\":\"Deep Night EP\"}]}";
        }
        text += "]}";
    }
    text += "]}";
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::net::parse_acoustid_lookup(text));
    }
}
BENCHMARK(BM_ParseAcoustIdLookup);

/// Answers the search of a screen: reads the query, finds the records and writes the reply. A program does it for each
/// query of its type, and reads the queries of all the printers and phones on the network.
void BM_AnswerSearch(benchmark::State& state) {
    using namespace dc::net::detail;  // NOLINT(google-build-using-namespace): the names are only for this test.
    const ServiceRecords records({"Vox on BAR-PC",
                                  "_deckcast._tcp",
                                  "deckcast-3f2a",
                                  8650,
                                  {{"product", "vox"}, {"key", std::string(64, 'a')}},
                                  ""});
    const auto query = write_dns(ServiceCollector("_deckcast._tcp").query()).value();
    for (auto _ : state) {
        const auto reply = records.answer(read_dns(query).value(), 0xC0A80114, true);
        benchmark::DoNotOptimize(write_dns(*reply));
    }
}
BENCHMARK(BM_AnswerSearch);

}  // namespace
