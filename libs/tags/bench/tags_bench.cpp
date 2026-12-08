// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/wav.hpp>
#include <deckcast/tags/tags.hpp>

#include <benchmark/benchmark.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

/// Makes a short WAV file with typical tags and a 200 KB cover, as a library scan finds them.
std::filesystem::path make_tagged_wav() {
    const auto file = std::filesystem::temp_directory_path() / "dc_tags_bench.wav";
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.assign(44100 * 2, 0.0f);
    (void)dc::formats::write_wav(file, audio, dc::formats::SampleFormat::int16);

    dc::tags::TrackTags tags;
    tags.title = "Benchmark Title";
    tags.artist = "Benchmark Artist";
    tags.album = "Benchmark Album";
    tags.genre = "Techno";
    tags.key = "8A";
    tags.bpm = 128.0;
    tags.track_number = 1;
    dc::tags::Picture cover;
    cover.mime_type = "image/jpeg";
    cover.data.assign(200 * 1024, std::byte{0x5a});
    tags.pictures.push_back(cover);
    (void)dc::tags::write_tags(file, tags);
    return file;
}

/// Measures read_tags(), which a library scan calls for each file.
void BM_ReadTags(benchmark::State& state) {
    const auto file = make_tagged_wav();
    for (auto _ : state) {
        auto tags = dc::tags::read_tags(file);
        benchmark::DoNotOptimize(tags);
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
}
BENCHMARK(BM_ReadTags);

/// Measures read_file(), which also reads the audio properties.
void BM_ReadFile(benchmark::State& state) {
    const auto file = make_tagged_wav();
    for (auto _ : state) {
        auto info = dc::tags::read_file(file);
        benchmark::DoNotOptimize(info);
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
}
BENCHMARK(BM_ReadFile);

}  // namespace
