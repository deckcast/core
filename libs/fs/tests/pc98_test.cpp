// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/pc98.hpp>

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The geometry of a 1.2 MB PC-98 disk.
const Pc98Geometry kPc98{77, 2, 8, 1024};

/// Makes sectors with a pattern that depends on each byte and sector.
std::vector<u8> pattern(const Pc98Geometry& g) {
    std::vector<u8> out(usize{g.cylinders} * g.heads * g.sectors * g.sector_bytes);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(i * 7 + i / g.sector_bytes);
    }
    return out;
}

/// Writes bytes to a file in the temporary folder and gives its path.
std::filesystem::path write_temp(const std::string& name, const std::vector<u8>& bytes) {
    const auto path = std::filesystem::temp_directory_path() / ("dc_pc98_" + name);
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path;
}

/// Encodes a 1.2 MB disk as D88 and decodes the same sectors, name and geometry.
TEST(Pc98, EncodesAndDecodesD88) {
    const auto image = pattern(kPc98);
    auto d88 = encode_d88(image, kPc98, d88_media(kPc98), "GAME DISK");
    ASSERT_TRUE(d88.ok());
    EXPECT_TRUE(is_d88(d88.value()));
    EXPECT_FALSE(is_fdi(d88.value()));
    EXPECT_EQ(d88.value()[0x1B], 0x20);
    auto disk = decode_d88(d88.value());
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().image, image);
    EXPECT_EQ(disk.value().geometry.cylinders, 77U);
    EXPECT_EQ(disk.value().geometry.heads, 2U);
    EXPECT_EQ(disk.value().geometry.sectors, 8U);
    EXPECT_EQ(disk.value().geometry.sector_bytes, 1024U);
    EXPECT_EQ(disk.value().name, "GAME DISK");
    EXPECT_EQ(disk.value().missing, 0U);
    EXPECT_FALSE(disk.value().write_protected);
}

/// Reads sectors out of order, a wrong data size field, a bad sector, a missing sector, the old 672-byte header and
/// a second disk after the first.
TEST(Pc98, ReadsTheQuirksOfD88) {
    const Pc98Geometry g{2, 1, 3, 256};
    std::vector<u8> f(0x2A0, 0);
    f[0x1A] = 0x10;
    f[0x1B] = 0x10;
    /// Adds a sector with its header; size is the data size field.
    const auto sector = [&f](u8 c, u8 r, u8 count, u32 size, u8 status, u8 fill) {
        std::vector<u8> h(16, 0);
        h[0] = c;
        h[2] = r;
        h[3] = 1;
        h[4] = count;
        h[8] = status;
        h[14] = static_cast<u8>(size);
        h[15] = static_cast<u8>(size >> 8U);
        f.insert(f.end(), h.begin(), h.end());
        f.insert(f.end(), 256, fill);
    };
    f[0x20] = 0xA0;
    f[0x21] = 0x02;
    sector(0, 3, 3, 256, 0, 0x33);
    sector(0, 1, 3, 0, 0, 0x11);  // the size field is 0, the data has 256 bytes
    sector(0, 2, 3, 256, 0xB0, 0x22);
    const auto second = static_cast<u32>(f.size());
    f[0x24] = static_cast<u8>(second);
    f[0x25] = static_cast<u8>(second >> 8U);
    sector(1, 1, 2, 256, 0, 0x44);
    sector(1, 3, 2, 256, 0, 0x66);
    const auto size = static_cast<u32>(f.size());
    for (u32 i = 0; i < 4; ++i) {
        f[0x1C + i] = static_cast<u8>(size >> (8 * i));
    }
    f.insert(f.end(), f.begin(), f.end());  // a second disk

    ASSERT_TRUE(is_d88(f));
    auto disk = decode_d88(f);
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().geometry.sector_bytes, g.sector_bytes);
    EXPECT_EQ(disk.value().geometry.sectors, 3U);
    EXPECT_EQ(disk.value().geometry.cylinders, 2U);
    EXPECT_EQ(disk.value().geometry.heads, 1U);
    EXPECT_TRUE(disk.value().write_protected);
    EXPECT_EQ(disk.value().missing, 1U);
    EXPECT_EQ(disk.value().bad, 1U);
    const auto& img = disk.value().image;
    EXPECT_EQ(img[0], 0x11);
    EXPECT_EQ(img[256], 0x22);
    EXPECT_EQ(img[512], 0x33);
    EXPECT_EQ(img[768], 0x44);
    EXPECT_EQ(img[1024], 0x00);
    EXPECT_EQ(img[1280], 0x66);

    std::vector<u8> broken = f;
    broken[0x1B] = 0x55;
    EXPECT_FALSE(is_d88(broken));
    EXPECT_EQ(decode_d88(broken).error().code, ErrorCode::parse);
}

/// Encodes and decodes an FDI image, and refuses a header that does not agree with the file.
TEST(Pc98, EncodesAndDecodesFdi) {
    const auto image = pattern(kPc98);
    auto fdi = encode_fdi(image, kPc98);
    ASSERT_TRUE(fdi.ok());
    EXPECT_EQ(fdi.value().size(), 4096 + image.size());
    EXPECT_EQ(fdi.value()[4], 0x90);
    EXPECT_TRUE(is_fdi(fdi.value()));
    EXPECT_FALSE(is_d88(fdi.value()));
    auto disk = decode_fdi(fdi.value());
    ASSERT_TRUE(disk.ok());
    EXPECT_EQ(disk.value().image, image);
    EXPECT_EQ(disk.value().geometry.cylinders, 77U);

    auto cut = fdi.value();
    cut.pop_back();
    EXPECT_FALSE(is_fdi(cut));
    EXPECT_EQ(decode_fdi(cut).error().code, ErrorCode::parse);
    EXPECT_EQ(encode_fdi(cut, kPc98).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(encode_d88(cut, kPc98, 0x20).error().code, ErrorCode::invalid_argument);
}

/// Opens a FAT floppy in D88, FDI and HDM files as a block source and reads its files.
TEST(Pc98, OpensFatDisks) {
    const auto& format = *find_floppy_format("1.44 MB");
    auto made = make_floppy_image(format);
    ASSERT_TRUE(made.ok());
    auto image = FatImage::open(std::move(made).value());
    ASSERT_TRUE(image.ok());
    ASSERT_TRUE(image.value().add_file("/README.TXT", std::vector<u8>{'h', 'i'}).ok());
    const auto& bytes = image.value().bytes();
    auto g = pc98_geometry(bytes);
    ASSERT_TRUE(g.ok());
    EXPECT_EQ(g.value().cylinders, 80U);
    EXPECT_EQ(g.value().sectors, 18U);
    EXPECT_EQ(d88_media(g.value()), 0x20);

    const auto d88 = write_temp("disk.d88", encode_d88(bytes, g.value(), 0x20).value());
    const auto fdi = write_temp("disk.fdi", encode_fdi(bytes, g.value()).value());
    for (const auto& file : {d88, fdi}) {
        EXPECT_TRUE(is_pc98_image_file(file));
        auto source = open_pc98_source(file);
        ASSERT_TRUE(source.ok()) << source.error().message;
        auto volume = open_fat(*source.value());
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        auto entry = volume.value().find("/README.TXT");
        ASSERT_TRUE(entry.ok());
        EXPECT_EQ(entry.value().size, 2U);
        std::filesystem::remove(file);
    }

    const auto hdm = write_temp("disk.hdm", pattern(kPc98));
    EXPECT_TRUE(is_pc98_image_file(hdm));
    auto source = open_pc98_source(hdm);
    ASSERT_TRUE(source.ok());
    EXPECT_EQ(source.value()->block_size(), 1024U);
    EXPECT_EQ(source.value()->block_count(), 77U * 2 * 8);
    std::filesystem::remove(hdm);

    const auto other = write_temp("other.img", std::vector<u8>(4096, 1));
    EXPECT_FALSE(is_pc98_image_file(other));
    EXPECT_FALSE(open_pc98_source(other).ok());
    std::filesystem::remove(other);
}

}  // namespace
}  // namespace dc::fs
