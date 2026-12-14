// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "exfat_image.hpp"

namespace dc::fs {
namespace {

using test::ExfatImage;

/// Gives byte i of the data of a test file: (i * 13 + seed) mod 256.
u8 data_byte(u64 i, u8 seed) {
    return static_cast<u8>(i * 13 + seed);
}

/// Gives the test data of a seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = data_byte(i, seed);
    }
    return out;
}

/// Makes the test volume: the label "Dub exFAT", a contiguous file, a chained file with a long name, a folder with
/// a file whose valid data length is shorter than its size, a hidden file, an empty file, and a chained folder of
/// 200 files. The root folder has two clusters in a chain.
ExfatImage make_volume() {
    ExfatImage img;
    std::vector<u8> root;
    /// Appends an entry set to the root folder.
    const auto add = [&root](const std::vector<u8>& set) { root.insert(root.end(), set.begin(), set.end()); };
    // The label, as the first entry.
    std::vector<u8> label(32, 0);
    label[0] = 0x83;
    const std::u16string name = u"Dub exFAT";
    label[1] = static_cast<u8>(name.size());
    for (usize i = 0; i < name.size(); ++i) {
        label[2 + 2 * i] = static_cast<u8>(name[i]);
    }
    add(label);

    const auto readme = pattern(300, 1);
    const u32 readme_at = img.allocate(1, false);
    img.write_data(readme_at, readme, false);
    add(ExfatImage::entry_set(u"readme.txt", 0x20, readme_at, readme.size(), readme.size(), true));

    const auto big = pattern(10000, 2);
    const u32 big_at = img.allocate(3, true);
    img.write_data(big_at, big, true);
    add(ExfatImage::entry_set(u"A long file name that needs four name entries.txt", 0x20, big_at, big.size(),
                              big.size(), false));

    const u32 photos_at = img.allocate(1, false);
    add(ExfatImage::entry_set(u"Photos", 0x10, photos_at, ExfatImage::kCluster, ExfatImage::kCluster, true));
    const auto beach = pattern(6000, 3);
    const u32 beach_at = img.allocate(2, false);
    img.write_data(beach_at, std::span<const u8>(beach).first(4000), false);
    const auto beach_set = ExfatImage::entry_set(u"beach été.jpg", 0x20, beach_at, beach.size(), 4000, true);
    std::copy(beach_set.begin(), beach_set.end(),
              img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(photos_at)));

    const auto hidden = pattern(50, 4);
    const u32 hidden_at = img.allocate(1, false);
    img.write_data(hidden_at, hidden, false);
    add(ExfatImage::entry_set(u"hidden.sys", 0x22, hidden_at, hidden.size(), hidden.size(), true));
    add(ExfatImage::entry_set(u"empty.bin", 0x20, 0, 0, 0, false));

    // A folder of 200 files of 3 entries each: 19,200 bytes in 5 chained clusters.
    std::vector<u8> many;
    for (int i = 0; i < 200; ++i) {
        const auto data = pattern(static_cast<usize>(i) * 7, 5);
        u32 at = 0;
        if (!data.empty()) {
            at = img.allocate(1, false);
            img.write_data(at, data, false);
        }
        std::u16string n = u"file ";
        for (const char c : std::to_string(i)) {
            n.push_back(static_cast<char16_t>(c));
        }
        const auto set = ExfatImage::entry_set(n, 0x20, at, data.size(), data.size(), true);
        many.insert(many.end(), set.begin(), set.end());
    }
    const u32 many_at = img.allocate(5, true);
    img.write_data(many_at, many, true);
    add(ExfatImage::entry_set(u"Many", 0x10, many_at, 5 * ExfatImage::kCluster, 5 * ExfatImage::kCluster, false));

    // The root folder: cluster 4, then one more cluster in its chain.
    const u32 more = img.allocate(1, false);
    img.set_fat(4, more);
    img.set_fat(more, 0xFFFFFFFF);
    EXPECT_LE(root.size(), 2U * ExfatImage::kCluster);
    std::copy_n(root.begin(), std::min<usize>(root.size(), ExfatImage::kCluster),
                img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(4)));
    if (root.size() > ExfatImage::kCluster) {
        std::copy(root.begin() + static_cast<std::ptrdiff_t>(ExfatImage::kCluster), root.end(),
                  img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(more)));
    }
    return img;
}

/// Reads all bytes of a file in parts of 1000 bytes.
std::vector<u8> read_all(ExfatVolume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    for (usize at = 0; at < out.size(); at += 1000) {
        auto n = v.read(e, at, std::span<u8>(out).subspan(at, std::min<usize>(1000, out.size() - at)));
        EXPECT_TRUE(n.ok()) << e.name << ": " << n.error().message;
    }
    return out;
}

/// Reads the test volume: the label, the names, the attributes, the dates and the data.
TEST(ExfatReader, ReadsAVolume) {
    auto img = make_volume();
    MemorySource source(img.bytes, 512);
    ASSERT_TRUE(has_exfat(source));
    auto opened = open_exfat(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& v = opened.value();
    EXPECT_EQ(v.info().label, "Dub exFAT");
    EXPECT_EQ(v.info().serial, 0x2026ABCDU);
    EXPECT_EQ(v.info().cluster_bytes, 4096U);
    EXPECT_EQ(v.info().revision, 0x0100);

    auto root = v.list(v.root());
    ASSERT_TRUE(root.ok()) << root.error().message;
    std::vector<std::string> names;
    for (const auto& e : root.value()) {
        names.push_back(e.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"Photos", "Many", "readme.txt",
                                               "A long file name that needs four name entries.txt", "hidden.sys",
                                               "empty.bin"}));
    const auto& readme = root.value()[2];
    EXPECT_EQ(readme.modified, (DateTime{2026, 12, 14, 10, 30, 43, 60}));
    EXPECT_FALSE(readme.hidden);
    EXPECT_TRUE(root.value()[4].hidden);

    std::map<std::string, Entry> all;
    ASSERT_TRUE(v.walk([&](const std::string& path, const Entry& e) {
                     all[path] = e;
                     return true;
                 }).ok());
    EXPECT_EQ(all.size(), 6U + 1U + 200U);
    EXPECT_EQ(read_all(v, all["/readme.txt"]), pattern(300, 1));
    EXPECT_EQ(read_all(v, all["/A long file name that needs four name entries.txt"]), pattern(10000, 2));
    auto beach = pattern(6000, 3);
    std::fill(beach.begin() + 4000, beach.end(), u8{0});
    EXPECT_EQ(read_all(v, all["/Photos/beach \xC3\xA9t\xC3\xA9.jpg"]), beach);
    EXPECT_EQ(read_all(v, all["/Many/file 199"]), pattern(199 * 7, 5));
    EXPECT_EQ(all["/empty.bin"].size, 0U);
    std::vector<u8> one(4);
    auto empty = v.read(all["/empty.bin"], 0, one);
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(empty.value(), 0U);

    auto found = v.find("/many/FILE 17");
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().size, 17U * 7U);
    EXPECT_FALSE(v.find("/Many/file 200").ok());
}

/// Leaves out an entry set whose checksum is wrong.
TEST(ExfatReader, SkipsEntrySetsWithABadChecksum) {
    auto img = make_volume();
    // The name of readme.txt is in the third entry of its set, after the label: change one letter.
    const usize readme_name = img.cluster_at(4) + 32 + 2 * 32 + 2;
    img.bytes[readme_name] = 'R';
    MemorySource source(img.bytes, 512);
    auto v = open_exfat(source);
    ASSERT_TRUE(v.ok());
    auto root = v.value().list(v.value().root());
    ASSERT_TRUE(root.ok());
    EXPECT_EQ(root.value().size(), 5U);
    EXPECT_FALSE(v.value().find("/readme.txt").ok());
    EXPECT_FALSE(v.value().find("/Readme.txt").ok());
}

/// Refuses a FAT32 volume and an empty source; the FAT reader refuses exFAT.
TEST(ExfatReader, RefusesOtherVolumes) {
    MemoryDrive drive(u64{40} << 20U);
    ASSERT_TRUE(write_fat32(drive, 0, drive.size(), {}).ok());
    MemorySource fat(drive.bytes(), 512);
    EXPECT_FALSE(has_exfat(fat));
    EXPECT_EQ(open_exfat(fat).error().code, ErrorCode::parse);
    const std::vector<u8> zeros(1u << 20U);
    MemorySource empty(zeros, 512);
    EXPECT_FALSE(open_exfat(empty).ok());
    auto img = make_volume();
    MemorySource exfat(img.bytes, 512);
    EXPECT_FALSE(has_fat(exfat));
    EXPECT_EQ(open_fat(exfat).error().code, ErrorCode::unsupported);
}

/// Stops at a FAT chain that loops, in a folder and in a file.
TEST(ExfatReader, StopsAtLoops) {
    auto img = make_volume();
    MemorySource clean(img.bytes, 512);
    auto first = open_exfat(clean);
    ASSERT_TRUE(first.ok());
    auto many = first.value().find("/Many");
    auto big = first.value().find("/A long file name that needs four name entries.txt");
    ASSERT_TRUE(many.ok() && big.ok());
    // The second cluster of each chain points back to the first.
    img.set_fat(static_cast<u32>(many.value().id) + 2, static_cast<u32>(many.value().id));
    img.set_fat(static_cast<u32>(big.value().id) + 2, static_cast<u32>(big.value().id));
    MemorySource source(img.bytes, 512);
    auto v = open_exfat(source);
    ASSERT_TRUE(v.ok());
    auto listed = v.value().list(many.value());
    ASSERT_TRUE(listed.ok());
    EXPECT_LT(listed.value().size(), 200U);
    auto file = v.value().find("/A long file name that needs four name entries.txt");
    ASSERT_TRUE(file.ok());
    std::vector<u8> out(static_cast<usize>(file.value().size));
    // The loop gives the clusters again, so the read ends; it reads the first two clusters again in place of the
    // third.
    auto n = v.value().read(file.value(), 0, out);
    ASSERT_TRUE(n.ok());
}

/// Changes random bytes of the volume; the reader gives errors, but does not crash or loop.
TEST(ExfatReader, SurvivesDamagedVolumes) {
    const auto good = make_volume();
    std::mt19937 random(1980);
    for (int round = 0; round < 200; ++round) {
        auto bytes = good.bytes;
        for (int i = 0; i < 20; ++i) {
            // Most changes go to the boot sector, the FAT and the first clusters.
            const usize limit = round % 4 == 0 ? 512 : round % 4 == 1 ? 64 * 512 : 200 * 1024;
            bytes[random() % limit] = static_cast<u8>(random());
        }
        MemorySource source(bytes, 512);
        auto v = open_exfat(source);
        if (!v.ok()) {
            continue;
        }
        std::vector<u8> buffer(8192);
        (void)v.value().walk([&](const std::string&, const Entry& e) {
            if (!e.folder) {
                (void)v.value().read(e, 0, buffer);
            }
            return true;
        });
    }
}

}  // namespace
}  // namespace dc::fs
