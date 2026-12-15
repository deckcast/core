// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/des.hpp>
#include <deckcast/minidisc/layout.hpp>
#include <deckcast/minidisc/netmd.hpp>
#include <deckcast/minidisc/netmd_download.hpp>
#include <deckcast/minidisc/titles.hpp>
#include <deckcast/minidisc/utoc.hpp>

#include "../tests/emulated_netmd.hpp"

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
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

namespace {

/// Measures DES-CBC encryption of 1 MiB, the cipher of the NetMD audio packets.
void BM_DesCbc(benchmark::State& state) {
    const std::array<u8, 8> key{0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    const md::Des des(key);
    std::vector<u8> data(1 << 20, 0x5A);
    for (auto _ : state) {
        md::DesBlock iv{};
        des.encrypt_cbc(data, iv);
        benchmark::DoNotOptimize(data.data());
    }
    state.SetBytesProcessed(static_cast<dc::s64>(state.iterations()) * static_cast<dc::s64>(data.size()));
}
BENCHMARK(BM_DesCbc);

}  // namespace

namespace {

/// Measures the preparation of 10 seconds of PCM for the wire: the byte swap and the padding.
void BM_MakePcmTrack(benchmark::State& state) {
    std::vector<dc::s16> samples(44100 * 2 * 10);
    for (usize i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<dc::s16>(i * 31);
    }
    for (auto _ : state) {
        auto track = md::make_pcm_track(samples);
        benchmark::DoNotOptimize(track);
    }
    state.SetBytesProcessed(static_cast<dc::s64>(state.iterations()) * static_cast<dc::s64>(samples.size() * 2));
}
BENCHMARK(BM_MakePcmTrack);

/// Measures a full download of 10 seconds of PCM to the emulated device, with dummy keys. The
/// emulated device decrypts the audio too, so the time is about twice the host time.
void BM_DownloadTrack(benchmark::State& state) {
    md::DownloadKeys keys;
    keys.main.root_key.fill(0x42);
    keys.main.chain.assign(32, 0xC0);
    std::vector<dc::s16> samples(44100 * 2 * 10, 0x1234);
    const md::WireTrack track = md::make_pcm_track(samples).value();
    md::DownloadOptions options;
    options.random = [](std::span<u8> out) { std::fill(out.begin(), out.end(), u8{0x33}); };
    for (auto _ : state) {
        md::test::EmulatedNetmd usb;
        usb.root_key = keys.main.root_key;
        md::NetmdDevice device(usb);
        auto receipt = md::download_track(device, keys, track, "Bench", options);
        benchmark::DoNotOptimize(receipt);
    }
    state.SetBytesProcessed(static_cast<dc::s64>(state.iterations()) * static_cast<dc::s64>(track.data.size()));
}
BENCHMARK(BM_DownloadTrack);

}  // namespace
