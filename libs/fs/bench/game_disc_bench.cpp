// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The benchmarks of the readers of game discs: the file systems, the tracks as files, and the search for the console.

#include "../tests/game_disc_images.hpp"

#include <deckcast/fs/console_disc.hpp>
#include <deckcast/fs/nintendo_disc.hpp>
#include <deckcast/fs/opera.hpp>
#include <deckcast/fs/track_volume.hpp>
#include <deckcast/fs/xdvdfs.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc;

/// Gives 2000 files of 100 bytes in 20 folders.
std::vector<fs::test::GameFile> many_files() {
    std::vector<fs::test::GameFile> out;
    for (int folder = 0; folder < 20; ++folder) {
        for (int file = 0; file < 100; ++file) {
            out.push_back(
                {"Folder" + std::to_string(folder) + "/file" + std::to_string(file) + ".dat", std::vector<u8>(100, 1)});
        }
    }
    return out;
}

/// Opens a disc in each iteration and walks it.
/// @param bytes The disc.
/// @param open The function that opens the volume.
template <typename Open>
void open_and_walk(benchmark::State& state, std::vector<u8> bytes, Open open) {
    fs::MemorySource source(std::move(bytes), 2048);
    s64 walked = 0;
    for (auto _ : state) {
        auto volume = open(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        (void)volume.value().walk([&walked](const std::string&, const fs::Entry&) {
            ++walked;
            return true;
        });
    }
    state.SetItemsProcessed(walked);
}

/// Opens a 3DO disc with 2000 files and walks it.
void BM_OperaOpenWalk(benchmark::State& state) {
    open_and_walk(state, fs::test::make_opera_disc(many_files()), fs::open_opera);
}
BENCHMARK(BM_OperaOpenWalk);

/// Opens an Xbox disc with 2000 files and walks it.
void BM_XdvdfsOpenWalk(benchmark::State& state) {
    open_and_walk(state, fs::test::make_xdvdfs_disc(many_files()), fs::open_xdvdfs);
}
BENCHMARK(BM_XdvdfsOpenWalk);

/// Opens a GameCube disc with 2000 files and walks it.
void BM_NintendoOpenWalk(benchmark::State& state) {
    open_and_walk(state, fs::test::make_nintendo_disc(many_files()), fs::open_nintendo_disc);
}
BENCHMARK(BM_NintendoOpenWalk);

/// Looks for the console of a disc that is not for a console. The image browser does this for each disc, so this is
/// the time that the search adds to an ordinary disc.
void BM_IdentifyOtherDisc(benchmark::State& state) {
    fs::MemorySource source(std::vector<u8>(usize{1} << 20, 0x11), 2048);
    for (auto _ : state) {
        benchmark::DoNotOptimize(fs::identify_console_disc(source, 0, nullptr));
    }
}
BENCHMARK(BM_IdentifyOtherDisc);

/// Gives an image with one audio track that has no file, so its sectors are zeros and a benchmark measures only the
/// volume.
/// @param sectors The length of the track.
std::unique_ptr<fs::DiscImage> silent_image(s32 sectors) {
    fs::DiscLayout layout;
    fs::ImageTrack track;
    track.number = 1;
    track.session = 1;
    track.mode = fs::TrackMode::audio;
    track.end = sectors;
    layout.tracks.push_back(track);
    fs::ImageSession session;
    session.number = 1;
    session.leadout = sectors;
    layout.sessions.push_back(session);
    return std::make_unique<fs::DiscImage>(std::move(layout), std::vector<std::filesystem::path>{},
                                           std::vector<fs::ImageExtent>{});
}

/// Reads an audio track of 32 MB as a WAV file in parts of 64 KiB, which do not agree with the sectors.
void BM_TrackVolumeRead(benchmark::State& state) {
    const auto image = silent_image(14000);
    fs::TrackVolume volume(*image, {});
    const auto files = volume.list(volume.root());
    const auto& file = files.value().front();
    std::vector<u8> part(usize{1} << 16);
    for (auto _ : state) {
        for (u64 at = 0; at < file.size;) {
            const auto n = volume.read(file, at, part);
            if (!n.ok() || n.value() == 0) {
                state.SkipWithError("The track cannot be read");
                return;
            }
            at += n.value();
        }
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(file.size));
}
BENCHMARK(BM_TrackVolumeRead);

}  // namespace
