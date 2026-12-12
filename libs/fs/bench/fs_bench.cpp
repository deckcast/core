// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

#include "../tests/iso_builder.hpp"

using dc::s64;
using dc::u64;
using dc::u8;

namespace {

/// Gives an image with 40 folders of 40 files each, like a disc of photos.
std::vector<u8> photo_disc() {
    std::vector<dc::fs::test::TestFolder> folders;
    std::vector<dc::fs::test::TestFile> files;
    for (int f = 0; f < 40; ++f) {
        const std::string name = "DIR" + std::to_string(f);
        folders.push_back({name, std::u16string(name.begin(), name.end())});
        for (int i = 0; i < 40; ++i) {
            const std::string file = "IMG" + std::to_string(i) + ".JPG";
            files.push_back(
                {name, file + ";1", std::u16string(file.begin(), file.end()), std::vector<u8>(64, 1), 0, false});
        }
    }
    return dc::fs::test::build_iso(folders, files);
}

/// Opens the volume and walks all folders. Explore and the image browser do this for each disc.
void BM_IsoWalk(benchmark::State& state) {
    dc::fs::MemorySource source(photo_disc(), 2048);
    s64 entries = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_iso9660(source);
        (void)volume.value().walk([&](const std::string&, const dc::fs::Entry&) {
            ++entries;
            return true;
        });
    }
    state.SetItemsProcessed(entries);
}
BENCHMARK(BM_IsoWalk);

/// Reads a file of 8 MiB in 64 KiB parts, as an extract does.
void BM_IsoRead(benchmark::State& state) {
    std::vector<dc::fs::test::TestFile> files;
    files.push_back({"", "BIG.BIN;1", u"big.bin", std::vector<u8>(8u << 20, 7), 0, false});
    dc::fs::MemorySource source(dc::fs::test::build_iso({}, files), 2048);
    auto volume = dc::fs::open_iso9660(source).value();
    const auto big = volume.find("/big.bin").value();
    std::vector<u8> buffer(64 << 10);
    for (auto _ : state) {
        for (u64 at = 0; at < big.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.read(big, at, buffer).value());
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(big.size));
}
BENCHMARK(BM_IsoRead);

}  // namespace
