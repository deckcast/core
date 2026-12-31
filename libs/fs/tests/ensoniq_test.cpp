// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/ensoniq.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The bytes of one block.
constexpr usize kBlock = 512;

/// Writes a big-endian value of n bytes.
void put_be(std::vector<u8>& b, usize at, u32 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * (n - 1 - i)));
    }
}

/// Sets the FAT entry of a block (block 5 holds the entries of blocks 0 to 169).
void set_fat(std::vector<u8>& img, u32 block, u32 next) {
    put_be(img, (5 + block / 170) * kBlock + (block % 170) * 3, next, 3);
}

/// Writes a 26-byte directory entry: the type, the name, the size, the contiguous blocks and the first block.
void put_entry(std::vector<u8>& img, usize dir_block, usize index, u8 type, const std::string& name, u32 blocks,
               u32 contiguous, u32 first, u32 bytes = 0) {
    const usize at = dir_block * kBlock + index * 26;
    img[at + 1] = type;
    for (usize i = 0; i < 12; ++i) {
        img[at + 2 + i] = i < name.size() ? static_cast<u8>(name[i]) : ' ';
    }
    put_be(img, at + 14, blocks, 2);
    put_be(img, at + 16, contiguous, 2);
    put_be(img, at + 18, first, 4);
    put_be(img, at + 23, bytes, 3);
}

/// Fills a block with a pattern that starts at seed.
void fill_block(std::vector<u8>& img, u32 block, u8 seed) {
    for (usize i = 0; i < kBlock; ++i) {
        img[block * kBlock + i] = static_cast<u8>(seed + i * 7);
    }
}

/// Makes a double density disk of the given family. The main directory has a contiguous instrument, a bank in
/// three parts, a folder with a song, and an entry that points outside the disk.
std::vector<u8> make_disk(bool vfx = false) {
    std::vector<u8> img(1600 * kBlock, 0);
    for (usize i = 0; i < kBlock; i += 2) {
        img[i] = 0x6D;
        img[i + 1] = 0xB6;
    }
    const usize id = kBlock;
    put_be(img, id + 4, 10, 2);
    put_be(img, id + 6, 2, 2);
    put_be(img, id + 8, 80, 2);
    put_be(img, id + 10, 512, 4);
    put_be(img, id + 14, 1600, 4);
    img[id + 30] = 0xFF;
    for (usize i = 0; i < 7; ++i) {
        img[id + 31 + i] = static_cast<u8>("SAMPLES"[i]);
    }
    img[id + 38] = 'I';
    img[id + 39] = 'D';
    const usize os = 2 * kBlock;
    put_be(img, os, 1500, 4);
    put_be(img, os + 8, vfx ? 1 : 0, 2);
    img[os + 28] = 'O';
    img[os + 29] = 'S';
    for (u32 b = 0; b < 15; ++b) {
        set_fat(img, b, 1);
    }
    put_entry(img, 3, 0, 3, "PIANO", 3, 3, 20, vfx ? 1200 : 0);
    for (u32 b = 20; b < 23; ++b) {
        fill_block(img, b, static_cast<u8>(b));
        set_fat(img, b, b + 1 == 23 ? 1 : b + 1);
    }
    put_entry(img, 3, 1, 23, "STRINGS", 3, 1, 30);
    fill_block(img, 30, 1);
    fill_block(img, 340, 2);
    fill_block(img, 41, 3);
    set_fat(img, 30, 340);
    set_fat(img, 340, 41);
    set_fat(img, 41, 1);
    put_entry(img, 3, 2, 2, "SONGS", 2, 2, 50);
    set_fat(img, 50, 51);
    set_fat(img, 51, 1);
    put_entry(img, 50, 0, 8, "PARENT", 2, 2, 3);
    put_entry(img, 50, 1, 6, "TUNE", 1, 1, 60);
    fill_block(img, 60, 9);
    set_fat(img, 60, 1);
    put_entry(img, 3, 3, 3, "BROKEN", 2, 2, 5000);
    return img;
}

/// Gives the bytes of blocks of the image, one after the other.
std::vector<u8> blocks_of(const std::vector<u8>& img, const std::vector<u32>& blocks) {
    std::vector<u8> out;
    for (const u32 b : blocks) {
        out.insert(out.end(), img.begin() + static_cast<std::ptrdiff_t>(b * kBlock),
                   img.begin() + static_cast<std::ptrdiff_t>((b + 1) * kBlock));
    }
    return out;
}

/// Reads all bytes of a file of the volume.
std::vector<u8> read_all(EnsoniqVolume& volume, const Entry& file) {
    std::vector<u8> out(static_cast<usize>(file.size));
    auto n = volume.read(file, 0, out);
    EXPECT_TRUE(n.ok());
    out.resize(n.ok() ? n.value() : 0);
    return out;
}

/// The reader gives the facts of the device ID and operating system blocks.
TEST(Ensoniq, ReadsTheDiskFacts) {
    const auto img = make_disk();
    MemorySource source(img, 512);
    ASSERT_TRUE(has_ensoniq(source));
    auto volume = open_ensoniq(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    const auto& info = volume.value().info();
    EXPECT_EQ(info.family, EnsoniqFamily::eps);
    EXPECT_EQ(info.label, "SAMPLES");
    EXPECT_EQ(info.blocks, 1600U);
    EXPECT_EQ(info.free_blocks, 1500U);
    EXPECT_EQ(info.sectors, 10);
    EXPECT_EQ(info.heads, 2);
    EXPECT_EQ(info.cylinders, 80);
    EXPECT_FALSE(info.has_os);
}

/// The reader lists the folders first, leaves out the parent pointer and the damaged entry, and reads files
/// through the FAT.
TEST(Ensoniq, ListsAndReadsFiles) {
    const auto img = make_disk();
    MemorySource source(img, 512);
    auto volume = open_ensoniq(source);
    ASSERT_TRUE(volume.ok());
    auto& v = volume.value();
    auto top = v.list(v.root());
    ASSERT_TRUE(top.ok());
    ASSERT_EQ(top.value().size(), 3U);
    EXPECT_EQ(top.value()[0].name, "SONGS");
    EXPECT_TRUE(top.value()[0].folder);
    EXPECT_EQ(top.value()[1].name, "PIANO");
    EXPECT_EQ(top.value()[2].name, "STRINGS");

    auto piano = v.find("/piano");
    ASSERT_TRUE(piano.ok());
    EXPECT_EQ(piano.value().size, 3 * kBlock);
    EXPECT_EQ(read_all(v, piano.value()), blocks_of(img, {20, 21, 22}));
    auto facts = v.file_info(piano.value());
    ASSERT_TRUE(facts.ok());
    EXPECT_EQ(facts.value().type, 3);
    EXPECT_STREQ(ensoniq_type_name(facts.value().type), "EPS instrument");

    auto strings = v.find("STRINGS");
    ASSERT_TRUE(strings.ok());
    EXPECT_EQ(strings.value().extents.size(), 3U);
    EXPECT_EQ(read_all(v, strings.value()), blocks_of(img, {30, 340, 41}));
    std::vector<u8> part(100);
    auto n = v.read(strings.value(), kBlock - 50, part);
    ASSERT_TRUE(n.ok());
    ASSERT_EQ(n.value(), 100U);
    const auto all = blocks_of(img, {30, 340, 41});
    EXPECT_TRUE(std::equal(part.begin(), part.end(), all.begin() + kBlock - 50));

    auto tune = v.find("/SONGS/TUNE");
    ASSERT_TRUE(tune.ok());
    EXPECT_EQ(read_all(v, tune.value()), blocks_of(img, {60}));
    EXPECT_FALSE(v.find("/BROKEN").ok());
    EXPECT_FALSE(v.find("/SONGS/PARENT").ok());

    std::vector<std::string> paths;
    ASSERT_TRUE(v.walk([&paths](const std::string& path, const Entry&) {
                     paths.push_back(path);
                     return true;
                 }).ok());
    EXPECT_EQ(paths, (std::vector<std::string>{"/SONGS", "/SONGS/TUNE", "/PIANO", "/STRINGS"}));
}

/// A VFX-SD disk takes the byte count of the directory entry as the size.
TEST(Ensoniq, TakesTheByteCountOfTheVfx) {
    const auto img = make_disk(true);
    MemorySource source(img, 512);
    auto volume = open_ensoniq(source);
    ASSERT_TRUE(volume.ok());
    EXPECT_EQ(volume.value().info().family, EnsoniqFamily::vfx);
    auto piano = volume.value().find("/PIANO");
    ASSERT_TRUE(piano.ok());
    EXPECT_EQ(piano.value().size, 1200U);
}

/// The reader refuses a source without the signatures, and a device ID block with a bad block size.
TEST(Ensoniq, RefusesOtherSources) {
    MemorySource zeros(std::vector<u8>(1600 * kBlock, 0), 512);
    EXPECT_FALSE(has_ensoniq(zeros));
    EXPECT_FALSE(open_ensoniq(zeros).ok());
    MemorySource tiny(std::vector<u8>(kBlock, 0), 512);
    EXPECT_FALSE(has_ensoniq(tiny));
    auto img = make_disk();
    put_be(img, kBlock + 10, 1024, 4);
    MemorySource bad(img, 512);
    EXPECT_FALSE(open_ensoniq(bad).ok());
}

/// Makes a GKH header of 58 bytes as in the public images: 5 tags, with the offset 58 in the tag 0Bh.
std::vector<u8> gkh_header() {
    std::vector<u8> h(58, 0);
    const std::string magic = "TDDFI";
    std::copy(magic.begin(), magic.end(), h.begin());
    h[5] = 1;
    h[6] = 5;
    const std::array<u8, 5> ids{0x01, 0x0A, 0x0B, 0x15, 0x14};
    for (usize t = 0; t < ids.size(); ++t) {
        h[8 + t * 10] = ids[t];
    }
    h[28 + 6] = 58;
    return h;
}

/// A GKH image gives the offset of its blocks, and the blocks open as an Ensoniq disk.
TEST(Ensoniq, OpensAGkhImage) {
    auto file = gkh_header();
    const auto disk = make_disk();
    file.insert(file.end(), disk.begin(), disk.end());
    auto offset = gkh_data_offset(file);
    ASSERT_TRUE(offset.ok());
    EXPECT_EQ(offset.value(), 58U);

    const auto path = std::filesystem::temp_directory_path() / "deckcast_ensoniq_test.gkh";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    EXPECT_TRUE(is_gkh_file(path));
    auto source = open_gkh_source(path);
    ASSERT_TRUE(source.ok());
    EXPECT_EQ(source.value()->block_count(), 1600U);
    EXPECT_TRUE(has_ensoniq(*source.value()));
    std::filesystem::remove(path);
}

/// A file without the magic, or with an offset outside the file, is not a GKH image.
TEST(Ensoniq, RefusesABadGkhHeader) {
    EXPECT_FALSE(gkh_data_offset(make_disk()).ok());
    auto file = gkh_header();
    EXPECT_FALSE(gkh_data_offset(file).ok());
    file.resize(600, 0);
    file[28 + 6] = 0;
    file[28 + 7] = 0x10;
    EXPECT_FALSE(gkh_data_offset(file).ok());
}

/// A new disk of each density opens with its geometry, its label, its files and the count of its free blocks.
TEST(Ensoniq, MakesDisksThatTheReaderOpens) {
    for (const bool high : {false, true}) {
        std::vector<u8> a(1000);
        for (usize i = 0; i < a.size(); ++i) {
            a[i] = static_cast<u8>(i * 7);
        }
        const std::vector<u8> b(512 * 200, 0x31);
        auto image = make_ensoniq_image(std::vector<EnsoniqNewFile>{{"Drum Kit", 3, a}, {"PADS", 3, b}}, "drums", high);
        ASSERT_TRUE(image.ok()) << image.error().message;
        MemorySource src(image.value(), 512);
        ASSERT_TRUE(has_ensoniq(src));
        auto volume = open_ensoniq(src);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        auto& v = volume.value();
        EXPECT_EQ(v.info().family, EnsoniqFamily::eps);
        EXPECT_EQ(v.info().label, "DRUMS");
        EXPECT_EQ(v.info().blocks, high ? 3200U : 1600U);
        EXPECT_EQ(v.info().sectors, high ? 20U : 10U);
        EXPECT_FALSE(v.info().has_os);
        const u32 first = high ? 24 : 15;
        EXPECT_EQ(v.info().free_blocks, v.info().blocks - first - 202);
        const auto files = v.list(v.root()).value();
        ASSERT_EQ(files.size(), 2U);
        EXPECT_EQ(files[0].name, "DRUM KIT");
        const auto facts = v.file_info(files[1]).value();
        EXPECT_EQ(facts.type, 3);
        EXPECT_EQ(facts.first_block, first + 2);
        EXPECT_EQ(facts.contiguous, 200U);
        std::vector<u8> out(1024);
        EXPECT_EQ(v.read(files[0], 0, out).value(), 1024U);
        EXPECT_TRUE(std::equal(a.begin(), a.end(), out.begin()));
        EXPECT_TRUE(std::all_of(out.begin() + 1000, out.end(), [](u8 c) { return c == 0; }));
    }
}

/// Files that do not fit, equal names, bad names and more than 38 files are refused. A disk that is exactly full is
/// good.
TEST(Ensoniq, RefusesFilesThatCannotBeOnADisk) {
    using Files = std::vector<EnsoniqNewFile>;
    const std::vector<u8> data(10, 1);
    EXPECT_TRUE(make_ensoniq_image(Files{{"A", 3, std::vector<u8>(1585 * 512)}}).ok());
    EXPECT_FALSE(make_ensoniq_image(Files{{"A", 3, std::vector<u8>(1585 * 512 + 1)}}).ok());
    EXPECT_FALSE(make_ensoniq_image(Files{{"A", 3, data}, {"a", 3, data}}).ok());
    EXPECT_FALSE(make_ensoniq_image(Files{{"", 3, data}}).ok());
    EXPECT_FALSE(make_ensoniq_image(Files{{"THIRTEEN CHAR", 3, data}}).ok());
    EXPECT_FALSE(make_ensoniq_image(Files{{"A", 3, {}}}).ok());
    EXPECT_FALSE(make_ensoniq_image({}, "TOO LONG").ok());
    Files many;
    for (int i = 0; i < 38; ++i) {
        many.push_back({"F" + std::to_string(i), 3, data});
    }
    EXPECT_TRUE(make_ensoniq_image(many).ok());
    many.push_back({"LAST", 3, data});
    EXPECT_FALSE(make_ensoniq_image(many).ok());
}

}  // namespace
}  // namespace dc::fs
