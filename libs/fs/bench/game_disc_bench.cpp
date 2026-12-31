// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The benchmarks of the readers of game discs: the file systems, the tracks as files, and the search for the console.
// Also those of the encrypted discs and of the WIA and CHD images.

#include "../src/codecs.hpp"
#include "../src/flac_frame.hpp"
#include "../src/wii_cluster.hpp"
#include "../tests/chd_images.hpp"
#include "../tests/encrypted_disc_images.hpp"
#include "../tests/flac_writer.hpp"
#include "../tests/game_disc_images.hpp"

#include <deckcast/fs/console_disc.hpp>
#include <deckcast/fs/encrypted_disc.hpp>
#include <deckcast/fs/nintendo_disc.hpp>
#include <deckcast/fs/opera.hpp>
#include <deckcast/fs/packed_image.hpp>
#include <deckcast/fs/track_volume.hpp>
#include <deckcast/fs/xdvdfs.hpp>

#include <benchmark/benchmark.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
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

/// Reads a file of 32 MiB from an encrypted Wii partition in parts of 64 KiB.
void BM_WiiPartitionRead(benchmark::State& state) {
    const auto key = fs::test::test_key(7);
    fs::MemorySource source(fs::test::make_wii_disc({{"big.bin", std::vector<u8>(usize{32} << 20, 9)}}, key, key),
                            2048);
    const std::vector<fs::DiscKey> keys{key};
    auto disc = fs::open_wii_disc(source, keys);
    const auto file = disc.ok() ? disc.value()->find("/DATA/files/big.bin") : Result<fs::Entry>(disc.error());
    if (!file.ok()) {
        state.SkipWithError(file.error().message.c_str());
        return;
    }
    std::vector<u8> part(usize{1} << 16);
    for (auto _ : state) {
        for (u64 at = 0; at < file.value().size; at += part.size()) {
            benchmark::DoNotOptimize(disc.value()->read(file.value(), at, part));
        }
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(file.value().size));
}
BENCHMARK(BM_WiiPartitionRead);

/// Makes the hashes and the encryption of 2 MiB of a Wii disc, as the WIA reader does for each group.
void BM_WiiGroupRebuild(benchmark::State& state) {
    std::vector<u8> group(fs::detail::kWiiGroup, 0x5A);
    fs::detail::AesCbc aes(fs::test::test_key(7), fs::detail::AesCbc::Mode::encrypt);
    for (auto _ : state) {
        fs::detail::hash_wii_group(std::span<u8, fs::detail::kWiiGroup>(group));
        if (!fs::detail::encrypt_wii_clusters(aes, group)) {
            state.SkipWithError("This build has no OpenSSL");
            break;
        }
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(group.size()));
}
BENCHMARK(BM_WiiGroupRebuild);

/// Reads a CHD file of 16 MiB with deflate hunks of 4096 bytes.
void BM_ChdRead(benchmark::State& state) {
    fs::test::ChdContents contents;
    contents.codec = "zlib";
    contents.bytes.resize(usize{16} << 20);
    for (usize i = 0; i < contents.bytes.size(); ++i) {
        contents.bytes[i] = static_cast<u8>(i % 251 * (i >> 12));
    }
    contents.pack = [](const std::vector<u8>& hunk) {
        return fs::detail::deflate_block(hunk, fs::detail::DeflateWrap::raw, 6).value();
    };
    const auto file = std::filesystem::temp_directory_path() / "dc_chd_bench.chd";
    {
        const auto bytes = fs::test::make_chd(contents);
        std::ofstream(file, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto source = fs::open_packed_source(file);
        std::vector<u8> part(usize{1} << 16);
        const auto blocks = static_cast<u32>(part.size() / 2048);
        for (auto _ : state) {
            for (u64 at = 0; source.ok() && at < source.value()->block_count(); at += blocks) {
                benchmark::DoNotOptimize(source.value()->read(at, blocks, part));
            }
        }
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(contents.bytes.size()));
    std::filesystem::remove(file);
}
BENCHMARK(BM_ChdRead);

/// Decodes 64 FLAC frames of 4096 samples, as the sound tracks of a CHD file have them.
void BM_FlacFrames(benchmark::State& state) {
    constexpr u32 kSamples = 4096;
    constexpr usize kFrames = 64;
    std::vector<s32> channel(kSamples);
    for (u32 i = 0; i < kSamples; ++i) {
        channel[i] = static_cast<s32>(9000 * std::sin(i * 0.05)) + static_cast<s32>(i * 7919 % 13);
    }
    fs::test::BitWriter out;
    for (usize f = 0; f < kFrames; ++f) {
        fs::test::flac_header(out, kSamples, 1);
        fs::test::flac_fixed(out, channel, 16);
        fs::test::flac_fixed(out, channel, 16);
        out.align().bits(0, 16);
    }
    std::vector<s16> samples(kFrames * kSamples * 2);
    for (auto _ : state) {
        benchmark::DoNotOptimize(fs::detail::decode_flac_frames(out.bytes(), samples));
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(samples.size() * 2));
}
BENCHMARK(BM_FlacFrames);

}  // namespace
