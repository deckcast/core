// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/emu_e4.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <span>
#include <string>
#include <vector>

#include "emu_e4_image.hpp"

namespace dc::fs {
namespace {

/// Makes n bytes that start at seed.
std::vector<u8> bytes(usize n, u8 seed) {
    std::vector<u8> out(n);
    for (usize i = 0; i < n; ++i) {
        out[i] = static_cast<u8>(seed + i * 13 + (i >> 9));
    }
    return out;
}

/// Makes a volume with two folders: a bank of one cluster and a bank in three clusters out of order, and a sample
/// file of exactly one block.
std::vector<u8> make_volume() {
    test::E4TestFolder strings{"Strings", {}};
    strings.files.push_back({"Violin", "E4B0", bytes(1500, 1), {}});
    strings.files.push_back({"Cello", "E4B0", bytes(5000, 2), {9, 4, 7}});
    test::E4TestFolder winds{"Winds", {}};
    winds.files.push_back({"Flute", "E3S0", bytes(512, 3), {}});
    return test::build_emu_e4({strings, winds});
}

/// Lists the folders and the files with their sizes.
TEST(EmuE4, ListsFoldersAndFiles) {
    const auto img = make_volume();
    MemorySource source(img, 512);
    ASSERT_TRUE(has_emu_e4(source));
    auto volume = open_emu_e4(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto& v = volume.value();
    EXPECT_EQ(v.info().folders, 2U);
    EXPECT_EQ(v.info().files, 3U);
    EXPECT_EQ(v.info().blocks_per_cluster, 4U);
    const auto top = v.list(v.root());
    ASSERT_TRUE(top.ok()) << top.error().message;
    ASSERT_EQ(top.value().size(), 2U);
    EXPECT_EQ(top.value()[0].name, "Strings");
    EXPECT_TRUE(top.value()[0].folder);
    const auto files = v.list(top.value()[0]);
    ASSERT_TRUE(files.ok()) << files.error().message;
    ASSERT_EQ(files.value().size(), 2U);
    EXPECT_EQ(files.value()[0].name, "Violin.E4B");
    EXPECT_EQ(files.value()[0].size, 1500U);
    EXPECT_EQ(files.value()[1].name, "Cello.E4B");
    EXPECT_EQ(files.value()[1].size, 5000U);
    const auto flute = v.find("/winds/FLUTE.E3S0");
    ASSERT_TRUE(flute.ok()) << flute.error().message;
    EXPECT_EQ(flute.value().size, 512U);
    const auto facts = v.file_info(flute.value());
    ASSERT_TRUE(facts.ok());
    EXPECT_EQ(facts.value().type, "E3S0");
    EXPECT_EQ(facts.value().clusters, 1U);
    EXPECT_FALSE(v.find("/Winds/Oboe.E4B").ok());
}

/// Reads a file whose clusters are out of order, in parts, also through a source of 2048-byte blocks.
TEST(EmuE4, ReadsAFileInClusters) {
    const auto img = make_volume();
    const auto want = bytes(5000, 2);
    for (const u32 block : {512U, 2048U}) {
        std::vector<u8> padded(img);
        padded.resize((padded.size() + 2047) / 2048 * 2048, 0);
        MemorySource source(padded, block);
        auto volume = open_emu_e4(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        const auto cello = volume.value().find("/Strings/Cello.E4B").value();
        EXPECT_EQ(volume.value().file_info(cello).value().first_cluster, 9U);
        std::vector<u8> got(want.size());
        for (usize at = 0; at < got.size(); at += 700) {
            const usize n = std::min<usize>(700, got.size() - at);
            const auto r = volume.value().read(cello, at, std::span<u8>(got).subspan(at, n));
            ASSERT_TRUE(r.ok()) << r.error().message;
            ASSERT_EQ(r.value(), n);
        }
        EXPECT_EQ(got, want);
        std::vector<u8> past(10);
        EXPECT_EQ(volume.value().read(cello, 5000, past).value(), 0U);
    }
}

/// Walks the volume: each folder, then its files.
TEST(EmuE4, Walks) {
    const auto img = make_volume();
    MemorySource source(img, 512);
    auto volume = open_emu_e4(source);
    ASSERT_TRUE(volume.ok());
    std::vector<std::string> paths;
    ASSERT_TRUE(volume.value()
                    .walk([&](const std::string& path, const Entry&) {
                        /// Keeps the path.
                        paths.push_back(path);
                        return true;
                    })
                    .ok());
    const std::vector<std::string> expected{"/Strings", "/Strings/Violin.E4B", "/Strings/Cello.E4B", "/Winds",
                                            "/Winds/Flute.E3S0"};
    EXPECT_EQ(paths, expected);
}

/// Refuses a source without "EMU3" and tables in the wrong order, and leaves out a file whose chain ends early.
TEST(EmuE4, RefusesDamagedVolumes) {
    auto img = make_volume();
    {
        std::vector<u8> bad(img);
        bad[0] = 'X';
        MemorySource source(bad, 512);
        EXPECT_FALSE(has_emu_e4(source));
        EXPECT_FALSE(open_emu_e4(source).ok());
    }
    {
        std::vector<u8> bad(img);
        test::e4_put32(bad, 32, 2);
        MemorySource source(bad, 512);
        EXPECT_FALSE(has_emu_e4(source));
    }
    // The map says that cluster 9 (the first cluster of Cello) is the last one.
    test::e4_put16(img, 512 + 9 * 2, 0x7FFF);
    MemorySource source(img, 512);
    auto volume = open_emu_e4(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value().info().files, 2U);
    EXPECT_FALSE(volume.value().find("/Strings/Cello.E4B").ok());
}

}  // namespace
}  // namespace dc::fs
