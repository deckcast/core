// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/layout.hpp>
#include <deckcast/minidisc/netmd.hpp>
#include <deckcast/minidisc/titles.hpp>
#include <deckcast/minidisc/utoc.hpp>

#include "../tests/emulated_netmd.hpp"

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

using dc::s32;
using dc::s64;
using dc::u8;
using dc::usize;
namespace md = dc::minidisc;

namespace {

/// Makes a UTOC with tracks, each with two fragments and a title.
md::Utoc make_utoc(s32 tracks) {
    md::Utoc utoc;
    utoc.disc_title = "0;Benchmark disc//1-10;Group//";
    for (s32 i = 0; i < tracks; ++i) {
        md::UtocTrack track;
        const s32 base = i * 8;
        track.fragments = {md::Fragment{{base, 0, 0}, {base + 2, 31, 10}, 0xE6},
                           md::Fragment{{base + 4, 0, 0}, {base + 5, 31, 10}, 0xE6}};
        track.title = "Track " + std::to_string(i);
        utoc.tracks.push_back(track);
    }
    return utoc;
}

/// Measures the read of the three UTOC sectors of a disc with 100 tracks.
void BM_ParseUtoc(benchmark::State& state) {
    const md::Utoc utoc = make_utoc(100);
    const auto s0 = md::make_utoc0(utoc).value();
    const auto s1 = md::make_utoc1(utoc).value();
    const auto s2 = md::make_utoc2(utoc).value();
    for (auto _ : state) {
        auto parsed = md::parse_utoc(s0, s1, s2);
        benchmark::DoNotOptimize(parsed);
    }
}
BENCHMARK(BM_ParseUtoc);

/// Measures the write of the three UTOC sectors of a disc with 100 tracks.
void BM_MakeUtoc(benchmark::State& state) {
    const md::Utoc utoc = make_utoc(100);
    for (auto _ : state) {
        auto s0 = md::make_utoc0(utoc);
        auto s1 = md::make_utoc1(utoc);
        benchmark::DoNotOptimize(s0);
        benchmark::DoNotOptimize(s1);
    }
}
BENCHMARK(BM_MakeUtoc);

/// Measures a plan of 255 tracks with UTF-8 titles.
void BM_PlanDisc(benchmark::State& state) {
    std::vector<md::PlannedTrack> tracks;
    for (s32 i = 0; i < 255; ++i) {
        tracks.push_back({"Caf\xC3\xA9 \xE2\x80\x94 track " + std::to_string(i), 44100 * 20});
    }
    md::PlanOptions options;
    options.mode = md::Mode::lp4;
    options.free_clusters = md::disc_clusters(80);
    for (auto _ : state) {
        auto plan = md::plan_disc(tracks, options);
        benchmark::DoNotOptimize(plan);
    }
}
BENCHMARK(BM_PlanDisc);

/// Measures the read of all track titles of a disc with 50 tracks from the emulated device.
void BM_ReadTitles(benchmark::State& state) {
    md::test::EmulatedNetmd usb;
    for (s32 i = 0; i < 50; ++i) {
        usb.tracks.push_back(md::test::EmulatedTrack{"Title " + std::to_string(i), {}, 0x90, 0});
    }
    md::NetmdDevice device(usb);
    for (auto _ : state) {
        for (s32 i = 0; i < 50; ++i) {
            auto title = device.track_title(i);
            benchmark::DoNotOptimize(title);
        }
        usb.frames.clear();
    }
}
BENCHMARK(BM_ReadTitles);

}  // namespace
