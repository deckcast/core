// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "imd_writer.hpp"

#include <deckcast/fs/imd.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace dc::fs {
namespace {

/// Gives an image with a different pattern in each sector. Every fifth sector has one repeated byte.
std::vector<u8> make_image(const test::ImdLayout& g) {
    const usize size = usize{128} << g.size_code;
    std::vector<u8> image(usize{g.cylinders} * g.heads * g.sectors * size);
    for (usize i = 0; i < image.size(); ++i) {
        const usize sector = i / size;
        image[i] = static_cast<u8>(sector % 5 == 0 ? sector : sector * 7 + i * 3);
    }
    return image;
}

/// Each layout gives its image: with maps, with an interleave, and with other sector sizes.
TEST(Imd, DecodesEachLayout) {
    test::ImdLayout plain;
    test::ImdLayout maps;
    maps.maps = true;
    maps.interleave = 5;
    test::ImdLayout one_side;
    one_side.heads = 1;
    one_side.cylinders = 40;
    one_side.sectors = 9;
    one_side.size_code = 2;
    one_side.mode = 5;
    for (const auto& g : {plain, maps, one_side}) {
        const auto image = make_image(g);
        auto disk = decode_imd(test::build_imd(g, image));
        ASSERT_TRUE(disk.ok()) << disk.error().message;
        const auto& d = disk.value();
        EXPECT_EQ(d.cylinders, g.cylinders);
        EXPECT_EQ(d.heads, g.heads);
        EXPECT_EQ(d.first_sector, 1U);
        EXPECT_EQ(d.sectors_per_track, g.sectors);
        EXPECT_EQ(d.sector_size, 128U << g.size_code);
        EXPECT_EQ(d.fm, g.mode <= 2);
        EXPECT_EQ(d.missing, 0U);
        EXPECT_EQ(d.errors, 0U);
        EXPECT_EQ(d.comment, "IMD 1.18: 01/01/2026 12:00:00\r\nTest disk\r\n");
        EXPECT_EQ(d.image, image);
    }
}

/// A disk whose side 1 has the numbers 27 to 52 gives the same image as a disk that starts at 1 on each side.
TEST(Imd, DecodesSidesThatContinueTheNumbers) {
    test::ImdLayout g;
    g.continue_sides = true;
    const auto image = make_image(g);
    auto disk = decode_imd(test::build_imd(g, image));
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().sectors_per_track, 26U);
    EXPECT_EQ(disk.value().missing, 0U);
    EXPECT_EQ(disk.value().image, image);
}

/// A sector without data gives zeros and counts as missing. A sector with a data error keeps its data.
TEST(Imd, CountsMissingAndDamagedSectors) {
    std::vector<u8> file{'I', 'M', 'D', ' ', 0x1A, 0, 0, 0, 3, 0, 1, 2, 3};
    file.push_back(0);                   // Sector 1: no data.
    file.insert(file.end(), {6, 0x55});  // Sector 2: one byte, with a data error.
    file.push_back(1);
    file.insert(file.end(), 128, 0x77);
    auto disk = decode_imd(file);
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    // The file has no good sector 1, so the numbers start at 2.
    EXPECT_EQ(disk.value().first_sector, 2U);
    EXPECT_EQ(disk.value().errors, 1U);
    ASSERT_EQ(disk.value().image.size(), 256U);
    EXPECT_EQ(disk.value().image[0], 0x55);
    EXPECT_EQ(disk.value().image[200], 0x77);
}

/// Other files, a file that ends too early and a bad record are refused. No cut of a file reads past its end.
TEST(Imd, RefusesDamagedFiles) {
    test::ImdLayout g;
    g.cylinders = 2;
    const auto file = test::build_imd(g, make_image(g));
    EXPECT_FALSE(decode_imd({}).ok());
    EXPECT_FALSE(decode_imd(std::vector<u8>(100, 0)).ok());
    for (usize n = 0; n < file.size(); n += 97) {
        auto disk = decode_imd(std::span(file).first(n));
        if (disk.ok()) {
            EXPECT_LE(disk.value().cylinders, 2U);
        }
    }
    auto bad = file;
    const auto comment = static_cast<usize>(std::find(bad.begin(), bad.end(), u8{0x1A}) - bad.begin());
    bad[comment + 1] = 9;  // The mode of the first track.
    EXPECT_FALSE(decode_imd(bad).ok());
}

/// The file reader finds the signature and gives blocks of the sector size.
TEST(Imd, OpensAFile) {
    const auto path = std::filesystem::temp_directory_path() / "dc_imd_test.imd";
    test::ImdLayout g;
    const auto file = test::build_imd(g, make_image(g));
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    EXPECT_TRUE(is_imd_file(path));
    auto source = open_imd_source(path);
    ASSERT_TRUE(source.ok()) << source.error().message;
    EXPECT_EQ(source.value()->block_size(), 128U);
    EXPECT_EQ(source.value()->block_count(), 4004U);
    std::filesystem::remove(path);
    EXPECT_FALSE(is_imd_file(path));
    EXPECT_FALSE(open_imd_source(path).ok());
}

}  // namespace
}  // namespace dc::fs
