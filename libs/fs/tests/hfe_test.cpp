// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/hfe.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

#include "hfe_writer.hpp"

namespace dc::fs {
namespace {

/// Makes a flat image of a layout with a pattern that differs in each sector.
std::vector<u8> make_image(const test::HfeLayout& layout) {
    const usize size = usize{layout.cylinders} * layout.heads * layout.sectors * (128U << layout.size_code);
    std::vector<u8> image(size);
    for (usize i = 0; i < size; ++i) {
        image[i] = static_cast<u8>((i * 131) ^ (i >> 9));
    }
    return image;
}

/// Reads the header of an HFEv1 file.
TEST(Hfe, ReadsTheHeader) {
    test::HfeLayout layout;
    layout.cylinders = 2;
    const auto file = test::build_hfe(layout, make_image(layout));
    const auto info = read_hfe_info(file);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().version, 1);
    EXPECT_EQ(info.value().tracks, 2U);
    EXPECT_EQ(info.value().sides, 2U);
    EXPECT_EQ(info.value().encoding, HfeEncoding::isoibm_mfm);
    EXPECT_EQ(info.value().bitrate_kbps, 250U);
}

/// Refuses a file that is not an HFE file and a file whose track list is outside the file.
TEST(Hfe, RefusesBadFiles) {
    std::vector<u8> junk(1024, 0);
    EXPECT_FALSE(read_hfe_info(junk).ok());
    test::HfeLayout layout;
    layout.cylinders = 1;
    auto file = test::build_hfe(layout, make_image(layout));
    file.resize(600);
    EXPECT_FALSE(decode_hfe(file).ok());
}

/// Decodes a double density PC disk (HFEv1) into the same flat image.
TEST(Hfe, DecodesAnHfeV1Disk) {
    test::HfeLayout layout;
    layout.cylinders = 4;
    const auto image = make_image(layout);
    const auto disk = decode_hfe(test::build_hfe(layout, image));
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().cylinders, 4U);
    EXPECT_EQ(disk.value().heads, 2U);
    EXPECT_EQ(disk.value().sectors_per_track, 9U);
    EXPECT_EQ(disk.value().sector_size, 512U);
    EXPECT_EQ(disk.value().first_sector, 1U);
    EXPECT_EQ(disk.value().missing, 0U);
    EXPECT_TRUE(disk.value().bad_sectors.empty());
    EXPECT_EQ(disk.value().image, image);
}

/// Decodes an HFEv3 disk with opcodes in the stream, in the plain and in the reversed bit order.
TEST(Hfe, DecodesAnHfeV3DiskWithOpcodes) {
    for (const bool reverse : {false, true}) {
        test::HfeLayout layout;
        layout.cylinders = 3;
        layout.version = 3;
        layout.reverse_opcodes = reverse;
        const auto image = make_image(layout);
        const auto disk = decode_hfe(test::build_hfe(layout, image));
        ASSERT_TRUE(disk.ok()) << disk.error().message;
        EXPECT_EQ(disk.value().info.version, 3);
        EXPECT_EQ(disk.value().missing, 0U) << reverse;
        EXPECT_EQ(disk.value().image, image) << reverse;
    }
}

/// Decodes an Ensoniq-style disk (sectors from 0) and an Akai-style disk (1024-byte sectors).
TEST(Hfe, DecodesSamplerGeometries) {
    test::HfeLayout ensoniq;
    ensoniq.cylinders = 2;
    ensoniq.sectors = 10;
    ensoniq.first_sector = 0;
    const auto ens_image = make_image(ensoniq);
    const auto ens = decode_hfe(test::build_hfe(ensoniq, ens_image));
    ASSERT_TRUE(ens.ok()) << ens.error().message;
    EXPECT_EQ(ens.value().first_sector, 0U);
    EXPECT_EQ(ens.value().sectors_per_track, 10U);
    EXPECT_EQ(ens.value().image, ens_image);

    test::HfeLayout akai;
    akai.cylinders = 2;
    akai.sectors = 5;
    akai.size_code = 3;
    const auto akai_image = make_image(akai);
    const auto ak = decode_hfe(test::build_hfe(akai, akai_image));
    ASSERT_TRUE(ak.ok()) << ak.error().message;
    EXPECT_EQ(ak.value().sector_size, 1024U);
    EXPECT_EQ(ak.value().image, akai_image);
}

/// Decodes the FM tracks of an 8-inch disk, with each cell one time and two times wide, and finds a bad CRC.
TEST(Hfe, DecodesFmTracks) {
    for (const bool wide : {false, true}) {
        test::HfeLayout cmi;
        cmi.cylinders = 3;
        cmi.sectors = 26;
        cmi.size_code = 0;
        cmi.fm = true;
        cmi.wide_cells = wide;
        const auto image = make_image(cmi);
        const auto disk = decode_hfe(test::build_hfe(cmi, image));
        ASSERT_TRUE(disk.ok()) << disk.error().message;
        EXPECT_EQ(disk.value().info.encoding, HfeEncoding::isoibm_fm);
        EXPECT_EQ(disk.value().sectors_per_track, 26U);
        EXPECT_EQ(disk.value().sector_size, 128U);
        EXPECT_EQ(disk.value().missing, 0U) << wide;
        EXPECT_EQ(disk.value().image, image) << wide;
        cmi.bad_cylinder = 1;
        cmi.bad_sector = 7;
        const auto damaged = decode_hfe(test::build_hfe(cmi, image));
        ASSERT_TRUE(damaged.ok()) << damaged.error().message;
        EXPECT_EQ(damaged.value().missing, 2U);
        EXPECT_EQ(damaged.value().bad_sectors.size(), 2U);
    }
}

/// Reports a sector with a bad data CRC and counts it as missing.
TEST(Hfe, ReportsABadSector) {
    test::HfeLayout layout;
    layout.cylinders = 2;
    layout.bad_cylinder = 1;
    layout.bad_sector = 4;
    const auto disk = decode_hfe(test::build_hfe(layout, make_image(layout)));
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().missing, 2U);
    ASSERT_EQ(disk.value().bad_sectors.size(), 2U);
    EXPECT_EQ(disk.value().bad_sectors[0].cylinder, 1U);
    EXPECT_EQ(disk.value().bad_sectors[0].sector, 4U);
    EXPECT_TRUE(disk.value().bad_sectors[0].header_ok);
    EXPECT_FALSE(disk.value().bad_sectors[0].data_ok);
}

/// Opens an HFE file on disk as a source of 512-byte blocks.
TEST(Hfe, OpensAFileAsASource) {
    test::HfeLayout layout;
    layout.cylinders = 2;
    const auto image = make_image(layout);
    const auto path = std::filesystem::temp_directory_path() / "dc_hfe_test.hfe";
    {
        const auto file = test::build_hfe(layout, image);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    EXPECT_TRUE(is_hfe_file(path));
    auto source = open_hfe_source(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(source.ok()) << source.error().message;
    EXPECT_EQ(source.value()->block_size(), 512U);
    EXPECT_EQ(source.value()->block_count(), image.size() / 512);
    std::vector<u8> block(512);
    ASSERT_TRUE(source.value()->read(19, 1, block).ok());
    EXPECT_TRUE(std::equal(block.begin(), block.end(), image.begin() + 19 * 512));
}

}  // namespace
}  // namespace dc::fs
