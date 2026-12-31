// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/byte_order.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/nintendo_disc.hpp>
#include <deckcast/fs/opera.hpp>
#include <deckcast/fs/xdvdfs.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "game_disc_images.hpp"

namespace dc::fs {
namespace {

using test::GameFile;

/// Gives size bytes that depend on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 11 + seed + (i >> 9));
    }
    return out;
}

/// The files of the test discs: files in the root, in a folder and in a folder of that folder, and an empty file.
std::vector<GameFile> sample_files() {
    return {{"LaunchMe", pattern(5000, 1)},
            {"Art/logo.cel", pattern(2048, 2)},
            {"Art/Big/scene.dat", pattern(70001, 3)},
            {"Music/empty.str", {}},
            {"readme.txt", pattern(33, 4)}};
}

/// Expects that a volume has each file at the prefix and its path, with the same bytes.
void expect_files(Volume& volume, const std::vector<GameFile>& files, const std::string& prefix = "/") {
    for (const auto& f : files) {
        const auto entry = volume.find(prefix + f.path);
        ASSERT_TRUE(entry.ok()) << f.path;
        EXPECT_FALSE(entry.value().folder);
        ASSERT_EQ(entry.value().size, f.data.size()) << f.path;
        std::vector<u8> bytes(f.data.size() + 10);
        const auto n = volume.read(entry.value(), 0, bytes);
        ASSERT_TRUE(n.ok()) << n.error().message;
        bytes.resize(n.value());
        EXPECT_EQ(bytes, f.data) << f.path;
    }
}

/// Counts the files of a volume with walk().
usize count_files(Volume& volume) {
    usize files = 0;
    /// Counts one entry.
    const auto visit = [&files](const std::string&, const Entry& e) {
        files += e.folder ? 0 : 1;
        return true;
    };
    EXPECT_TRUE(volume.walk(visit).ok());
    return files;
}

/// Damages bytes at random places of the first part of an image and opens it many times. The reader must not crash or
/// loop; a sanitizer build finds a read outside a buffer.
template <class Open>
void open_damaged(const std::vector<u8>& image, usize keep, const Open& open) {
    std::mt19937 random(7);
    for (int round = 0; round < 300; ++round) {
        auto bytes = image;
        for (int i = 0; i < 12; ++i) {
            bytes[keep + random() % (bytes.size() - keep)] = static_cast<u8>(random());
        }
        MemorySource source(std::move(bytes), 2048);
        auto volume = open(source);
        if (volume.ok()) {
            (void)volume.value().walk([](const std::string&, const Entry&) { return true; });
        }
    }
}

/// An Opera volume gives its label, its folders and its files, also from a chain of folder blocks.
TEST(Opera, ReadsFilesFromAChainOfFolderBlocks) {
    const auto files = sample_files();
    for (const usize per_block : {usize{20}, usize{1}}) {
        MemorySource source(test::make_opera_disc(files, per_block), 2048);
        ASSERT_TRUE(has_opera(source));
        auto volume = open_opera(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        EXPECT_EQ(volume.value().info().label, "CD-ROM");
        EXPECT_EQ(volume.value().info().id, 0x12345678U);
        EXPECT_FALSE(volume.value().info().damaged);
        expect_files(volume.value(), files);
        EXPECT_EQ(count_files(volume.value()), files.size());
        const auto facts = volume.value().file_info(volume.value().find("/launchme").value());
        ASSERT_TRUE(facts.ok());
        EXPECT_EQ(facts.value().copies, 2U);
        EXPECT_EQ(facts.value().type, "data");
    }
}

/// A folder block that points to itself ends the folder, and the other entries stay.
TEST(Opera, StopsAtALoopOfFolderBlocks) {
    auto image = test::make_opera_disc({{"a", pattern(10, 1)}});
    // The first folder block (block 1) names itself as the next one, and its entry does not end the folder.
    endian::put_be32(&image[2048], 0);
    endian::put_be32(&image[2048 + 20], 0x40000002);
    MemorySource source(image, 2048);
    auto volume = open_opera(source);
    ASSERT_TRUE(volume.ok());
    EXPECT_TRUE(volume.value().info().damaged);
    EXPECT_EQ(count_files(volume.value()), 1U);
}

/// Damaged Opera volumes do not crash the reader.
TEST(Opera, SurvivesDamage) {
    open_damaged(test::make_opera_disc(sample_files(), 2), 2048, [](BlockSource& s) { return open_opera(s); });
}

/// An XDVDFS volume opens at byte 0 and in the game partition of a full Xbox 360 disc.
TEST(Xdvdfs, ReadsFilesOfEachPartitionPlace) {
    const auto files = sample_files();
    for (const usize partition : {usize{0}, usize{0x02080000}}) {
        MemorySource source(test::make_xdvdfs_disc(files, partition), 2048);
        EXPECT_EQ(find_xdvdfs(source), partition);
        auto volume = open_xdvdfs(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        EXPECT_EQ(volume.value().info().partition, partition);
        EXPECT_EQ(volume.value().info().created.year, 2002);
        EXPECT_FALSE(volume.value().info().damaged);
        expect_files(volume.value(), files);
        EXPECT_EQ(count_files(volume.value()), files.size());
    }
}

/// A folder of more than one sector keeps all its files.
TEST(Xdvdfs, ReadsALargeFolder) {
    std::vector<GameFile> files;
    for (int i = 0; i < 400; ++i) {
        files.push_back({"file number " + std::to_string(1000 + i) + ".bin", pattern(20, static_cast<u8>(i))});
    }
    MemorySource source(test::make_xdvdfs_disc(files), 2048);
    auto volume = open_xdvdfs(source);
    ASSERT_TRUE(volume.ok());
    expect_files(volume.value(), files);
    EXPECT_EQ(count_files(volume.value()), files.size());
}

/// Damaged XDVDFS volumes do not crash the reader.
TEST(Xdvdfs, SurvivesDamage) {
    open_damaged(test::make_xdvdfs_disc(sample_files()), 33 * 2048, [](BlockSource& s) { return open_xdvdfs(s); });
}

/// A GameCube disc and the data of a Wii partition give the header, the system files and the files.
TEST(NintendoDisc, ReadsGameCubeAndWiiLayouts) {
    const auto files = sample_files();
    for (const bool wii : {false, true}) {
        MemorySource source(test::make_nintendo_disc(files, wii), 2048);
        auto volume = open_nintendo_disc(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        const auto& info = volume.value().info();
        EXPECT_EQ(info.kind, wii ? NintendoDiscKind::wii : NintendoDiscKind::gamecube);
        EXPECT_EQ(info.game_id, "GTSE99");
        EXPECT_EQ(info.title, "Test Disc");
        EXPECT_FALSE(info.damaged);
        expect_files(volume.value(), files, "/files/");
        EXPECT_EQ(volume.value().find("/sys/boot.bin").value().size, 0x440U);
        EXPECT_EQ(volume.value().find("/sys/bi2.bin").value().size, 0x2000U);
        EXPECT_EQ(volume.value().find("/sys/apploader.img").value().size, 0x80U);
        EXPECT_EQ(volume.value().find("/sys/main.dol").value().size, 0x140U);
        EXPECT_EQ(count_files(volume.value()), files.size() + 5);
    }
}

/// A full Wii disc has encrypted partitions: the reader refuses it with a reason.
TEST(NintendoDisc, RefusesAnEncryptedWiiDisc) {
    auto image = test::make_nintendo_disc({}, true);
    image.resize(0x50000);
    endian::put_be32(&image[0x4FFFC], 0xC3F81A8E);
    MemorySource source(image, 2048);
    const auto volume = open_nintendo_disc(source);
    ASSERT_FALSE(volume.ok());
    EXPECT_EQ(volume.error().code, ErrorCode::unsupported);
}

/// Damaged file tables do not crash the reader.
TEST(NintendoDisc, SurvivesDamage) {
    open_damaged(test::make_nintendo_disc(sample_files()), 0x400, [](BlockSource& s) { return open_nintendo_disc(s); });
}

/// The openers give parse for a source that is not a game disc.
TEST(GameVolumes, RefuseOtherSources) {
    MemorySource source(std::vector<u8>(200 * 2048), 2048);
    EXPECT_EQ(open_opera(source).error().code, ErrorCode::parse);
    EXPECT_EQ(open_xdvdfs(source).error().code, ErrorCode::parse);
    EXPECT_EQ(open_nintendo_disc(source).error().code, ErrorCode::parse);
}

}  // namespace
}  // namespace dc::fs
