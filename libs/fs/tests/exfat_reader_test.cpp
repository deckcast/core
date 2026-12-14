// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/recover.hpp>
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

/// Clears the InUse bit of each entry of an entry set, as a delete does.
std::vector<u8> deleted_set(std::vector<u8> set) {
    for (usize at = 0; at < set.size(); at += 32) {
        set[at] &= 0x7F;
    }
    return set;
}

/// A volume with an allocation bitmap and deleted entry sets: a file without a FAT chain, a file whose FAT chain is
/// still there, a file whose FAT chain is gone and that skips a used cluster, a deleted folder with a file, and a
/// deleted file in a live folder. A file whose first cluster is in use and a set with a bad checksum are not listed.
TEST(ExfatReader, FindsDeletedFiles) {
    ExfatImage img;
    std::vector<u8> root;
    /// Appends an entry set to the root folder.
    const auto add = [&root](const std::vector<u8>& set) { root.insert(root.end(), set.begin(), set.end()); };
    std::vector<u32> used{4};
    const u32 bitmap_at = img.allocate(1, false);
    used.push_back(bitmap_at);
    std::vector<u8> bitmap_entry(32, 0);
    bitmap_entry[0] = 0x81;
    const auto bitmap_bytes = static_cast<u32>((img.bytes.size() / ExfatImage::kCluster + 7) / 8);
    for (u32 i = 0; i < 4; ++i) {
        bitmap_entry[20 + i] = static_cast<u8>(bitmap_at >> (8 * i));
        bitmap_entry[24 + i] = static_cast<u8>(bitmap_bytes >> (8 * i));
    }
    add(bitmap_entry);

    const auto keep = pattern(100, 1);
    const u32 keep_at = img.allocate(1, false);
    used.push_back(keep_at);
    img.write_data(keep_at, keep, false);
    add(ExfatImage::entry_set(u"keep.txt", 0x20, keep_at, keep.size(), keep.size(), true));

    auto photo = pattern(6000, 2);
    photo[0] = 0xFF;
    photo[1] = 0xD8;
    photo[2] = 0xFF;
    const u32 photo_at = img.allocate(2, false);
    img.write_data(photo_at, photo, false);
    add(deleted_set(ExfatImage::entry_set(u"Holiday photo.jpg", 0x20, photo_at, photo.size(), photo.size(), true)));

    const auto chained = pattern(10000, 3);
    const u32 chained_at = img.allocate(3, true);
    img.write_data(chained_at, chained, true);
    add(deleted_set(ExfatImage::entry_set(u"chained.bin", 0x20, chained_at, chained.size(), chained.size(), false)));

    // lost chain.bin: two clusters around a cluster of a live file, and no FAT chain any more.
    const auto lost = pattern(5000, 4);
    const u32 lost_at = img.allocate(1, false);
    const u32 between = img.allocate(1, false);
    const u32 lost_end = img.allocate(1, false);
    EXPECT_EQ(lost_end, lost_at + 2);
    used.push_back(between);
    img.write_data(lost_at, std::span<const u8>(lost).first(ExfatImage::kCluster), false);
    img.write_data(lost_end, std::span<const u8>(lost).subspan(ExfatImage::kCluster), false);
    add(deleted_set(ExfatImage::entry_set(u"lost chain.bin", 0x20, lost_at, lost.size(), lost.size(), false)));
    add(ExfatImage::entry_set(u"between.txt", 0x20, between, 10, 10, true));
    img.write_data(between, pattern(10, 5), false);

    // over.txt starts in the cluster of keep.txt; bad.txt has a wrong checksum.
    add(deleted_set(ExfatImage::entry_set(u"over.txt", 0x20, keep_at, 50, 50, true)));
    auto bad = deleted_set(ExfatImage::entry_set(u"bad.txt", 0x20, lost_end, 50, 50, true));
    bad[66] ^= 0x01;
    add(bad);

    // The deleted folder Old with inside.txt, whose set the delete did not change.
    const auto inside = pattern(700, 6);
    const u32 inside_at = img.allocate(1, false);
    img.write_data(inside_at, inside, false);
    const u32 old_at = img.allocate(1, false);
    const auto inside_set = ExfatImage::entry_set(u"inside.txt", 0x20, inside_at, inside.size(), inside.size(), true);
    img.write_data(old_at, inside_set, false);
    add(deleted_set(ExfatImage::entry_set(u"Old", 0x10, old_at, ExfatImage::kCluster, ExfatImage::kCluster, true)));

    // The live folder Docs with the deleted gone.pdf.
    auto pdf = pattern(2000, 7);
    std::memcpy(pdf.data(), "%PDF", 4);
    const u32 pdf_at = img.allocate(1, false);
    img.write_data(pdf_at, pdf, false);
    const u32 docs_at = img.allocate(1, false);
    used.push_back(docs_at);
    img.write_data(docs_at, deleted_set(ExfatImage::entry_set(u"gone.pdf", 0x20, pdf_at, pdf.size(), pdf.size(), true)),
                   false);
    add(ExfatImage::entry_set(u"Docs", 0x10, docs_at, ExfatImage::kCluster, ExfatImage::kCluster, true));

    std::copy(root.begin(), root.end(), img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(4)));
    for (const u32 c : used) {
        img.bytes[img.cluster_at(bitmap_at) + (c - 2) / 8] |= static_cast<u8>(1U << ((c - 2) % 8));
    }

    MemorySource source(img.bytes, 512);
    auto opened = open_exfat(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto found = opened.value().deleted();
    ASSERT_TRUE(found.ok()) << found.error().message;
    const auto& items = found.value();
    std::vector<std::string> paths;
    for (const auto& item : items) {
        paths.push_back(item.path + " " + to_string(item.confidence));
        EXPECT_FALSE(item.name_guessed);
    }
    EXPECT_EQ(paths, (std::vector<std::string>{"/Docs/gone.pdf high", "/Holiday photo.jpg high", "/Old medium",
                                               "/Old/inside.txt high", "/chained.bin high", "/lost chain.bin medium"}));
    ASSERT_EQ(items.size(), 6U);

    /// Reads all of a recovered file.
    const auto read_item = [&](const RecoveredFile& item) {
        std::vector<u8> out(static_cast<usize>(item.entry.size));
        auto n = read_recovered(source, item, 0, out);
        EXPECT_TRUE(n.ok() && n.value() == out.size()) << item.path;
        return out;
    };
    EXPECT_EQ(read_item(items[0]), pdf);
    EXPECT_EQ(read_item(items[1]), photo);
    EXPECT_EQ(items[1].entry.modified.year, 2026);
    EXPECT_TRUE(items[2].entry.folder);
    EXPECT_EQ(read_item(items[3]), inside);
    EXPECT_EQ(read_item(items[4]), chained);
    EXPECT_EQ(items[4].entry.extents.size(), 3U);
    EXPECT_EQ(read_item(items[5]), lost);
    ASSERT_EQ(items[5].entry.extents.size(), 2U);
    EXPECT_EQ(items[5].entry.extents[1].block, img.cluster_at(lost_end));

    // The volume of make_volume() has nothing deleted.
    const auto plain = make_volume();
    MemorySource plain_source(plain.bytes, 512);
    auto plain_volume = open_exfat(plain_source);
    ASSERT_TRUE(plain_volume.ok());
    auto none = plain_volume.value().deleted();
    ASSERT_TRUE(none.ok()) << none.error().message;
    EXPECT_TRUE(none.value().empty());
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
        (void)v.value().deleted();
    }
}

}  // namespace
}  // namespace dc::fs
