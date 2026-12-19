// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_format.hpp>

#include <gtest/gtest.h>

#include "erase_plan_apply.hpp"
#include "exfat_image.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 31 + seed);
    }
    return out;
}

/// Makes the nodes of a writer from paths and data. A path that ends with "/" is a folder.
std::vector<FatNode> make_nodes(const std::map<std::string, std::vector<u8>>& files) {
    std::vector<FatNode> nodes;
    for (const auto& [path, data] : files) {
        FatNode n;
        if (path.ends_with('/')) {
            n.path = path.substr(0, path.size() - 1);
            n.folder = true;
            nodes.push_back(std::move(n));
            continue;
        }
        n.path = path;
        n.size = data.size();
        const auto* d = &data;
        n.read = [d](u64 offset, std::span<u8> out) {
            std::copy_n(d->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return Result<void>{};
        };
        nodes.push_back(std::move(n));
    }
    return nodes;
}

/// Reads all of a file.
std::vector<u8> read_all(Volume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto n = v.read(e, 0, out);
    EXPECT_TRUE(n.ok()) << (n.ok() ? "" : n.error().message);
    return out;
}

/// Gives the data of each file of a volume by its path.
std::map<std::string, std::vector<u8>> all_files(Volume& v) {
    std::map<std::string, std::vector<u8>> out;
    EXPECT_TRUE(v.walk([&](const std::string& p, const Entry& e) {
                     if (!e.folder) {
                         out[p] = read_all(v, e);
                     }
                     return true;
                 }).ok());
    return out;
}

/// Gives the sum of the lengths of byte ranges.
u64 total(const std::vector<Extent>& ranges) {
    u64 n = 0;
    for (const auto& r : ranges) {
        n += r.length;
    }
    return n;
}

/// A FAT32 volume of the writer: a file and a folder with two files are erased; the other files stay, the clusters
/// become free, and FSInfo gives the free count as not known.
TEST(ErasePlan, ErasesOnFat32) {
    MemoryDrive drive(64U << 20U);
    const std::map<std::string, std::vector<u8>> files{
        {"keep.bin", pattern(70000, 1)},
        {"secret.txt", pattern(5000, 2)},
        {"Private/", {}},
        {"Private/a.doc", pattern(9000, 3)},
        {"Private/A long name of a photo.jpg", pattern(300000, 4)},
        {"Other/b.txt", pattern(12, 5)},
    };
    ASSERT_TRUE(write_fat32(drive, 0, drive.size(), make_nodes(files), {}).ok());
    std::vector<u8> bytes = drive.bytes();
    u64 free_before = 0;
    u64 erased = 0;
    {
        MemorySource source(bytes, 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        free_before = total(v.value().free_space().value());
        for (const char* path : {"/secret.txt", "/private"}) {
            auto plan = v.value().erase_plan(path);
            ASSERT_TRUE(plan.ok()) << path << ": " << plan.error().message;
            EXPECT_TRUE(plan.value().kept.empty());
            erased += total(plan.value().data);
            test::apply_plan(bytes, plan.value(), 0);
            EXPECT_TRUE(test::data_is(bytes, plan.value(), 0));
        }
    }
    MemorySource source(bytes, 512);
    auto v = open_fat(source);
    ASSERT_TRUE(v.ok());
    auto seen = all_files(v.value());
    EXPECT_EQ(seen.size(), 2U);
    EXPECT_EQ(seen["/keep.bin"], files.at("keep.bin"));
    EXPECT_EQ(seen["/Other/b.txt"], files.at("Other/b.txt"));
    EXPECT_FALSE(v.value().find("/Private").ok());
    // The clusters of the plans are free now: at least the bytes of the three files.
    EXPECT_EQ(total(v.value().free_space().value()) - free_before, erased);
    EXPECT_GE(erased, 5000U + 9000U + 300000U);
    // FSInfo (sector 1) gives the free count and the next free cluster as not known.
    EXPECT_TRUE(std::all_of(bytes.begin() + 512 + 488, bytes.begin() + 512 + 496, [](u8 b) { return b == 0xFF; }));
}

/// The exFAT image of the tests (no allocation bitmap): a chained file and a contiguous one. The FAT entries of
/// both become 0, the entry sets lose their InUse bits and names, and the other files stay.
TEST(ErasePlan, ErasesOnExfatWithoutABitmap) {
    test::ExfatImage img;
    std::vector<u8> root;
    const auto keep = pattern(5000, 1);
    const u32 keep_at = img.allocate(2, false);
    img.write_data(keep_at, keep, false);
    for (u32 c = keep_at; c < keep_at + 2; ++c) {
        img.set_fat(c, c + 1 < keep_at + 2 ? c + 1 : 0xFFFFFFFF);
    }
    const auto set_keep = test::ExfatImage::entry_set(u"keep.bin", 0x20, keep_at, keep.size(), keep.size(), true);
    root.insert(root.end(), set_keep.begin(), set_keep.end());
    const auto chained = pattern(10000, 2);
    const u32 chained_at = img.allocate(3, true);
    img.write_data(chained_at, chained, true);
    const auto set_chained = test::ExfatImage::entry_set(u"A secret file with a long name.txt", 0x20, chained_at,
                                                         chained.size(), chained.size(), false);
    root.insert(root.end(), set_chained.begin(), set_chained.end());
    std::copy(root.begin(), root.end(), img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(4)));
    img.set_fat(4, 0xFFFFFFFF);

    std::vector<u8> bytes = img.bytes;
    {
        MemorySource source(bytes, 512);
        auto v = open_exfat(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        auto plan = v.value().erase_plan("/a SECRET file with a long name.txt");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().data.size(), 3U);
        EXPECT_EQ(total(plan.value().data), 3U * test::ExfatImage::kCluster);
        test::apply_plan(bytes, plan.value(), 0x5A);
    }
    for (u32 i = 0; i < 3; ++i) {
        const usize at = 24 * 512 + usize{chained_at + 2 * i} * 4;
        EXPECT_TRUE(std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                bytes.begin() + static_cast<std::ptrdiff_t>(at + 4), [](u8 b) { return b == 0; }));
    }
    const usize set_at = img.cluster_at(4) + set_keep.size();
    EXPECT_EQ(bytes[set_at], 0x05);
    EXPECT_EQ(bytes[set_at + 32], 0x40);
    EXPECT_EQ(bytes[set_at + 64], 0x41);
    EXPECT_TRUE(std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(set_at + 65),
                            bytes.begin() + static_cast<std::ptrdiff_t>(set_at + 96), [](u8 b) { return b == 0; }));
    MemorySource source(bytes, 512);
    auto v = open_exfat(source);
    ASSERT_TRUE(v.ok());
    auto seen = all_files(v.value());
    ASSERT_EQ(seen.size(), 1U);
    EXPECT_EQ(seen["/keep.bin"], keep);
    auto gone = v.value().deleted();
    ASSERT_TRUE(gone.ok());
    EXPECT_TRUE(gone.value().empty());
}

/// Puts a little-endian value of n bytes at a byte offset.
void put_le(std::vector<u8>& bytes, usize at, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        bytes[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

/// Gives a little-endian value of n bytes at a byte offset.
u64 get_le(const std::vector<u8>& bytes, usize at, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v |= static_cast<u64>(bytes[at + i]) << (8 * i);
    }
    return v;
}

/// An exFAT volume of format_volume() (with its allocation bitmap) and two files added by hand: the bit of each
/// cluster of the erased folder and its file goes to 0, and the other bits stay.
TEST(ErasePlan, ErasesOnExfatWithABitmap) {
    MemoryDrive drive(32U << 20U);
    FormatOptions options;
    options.kind = VolumeKind::exfat;
    options.cluster_bytes = 4096;
    ASSERT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
    std::vector<u8> bytes = drive.bytes();
    const u64 heap = get_le(bytes, 88, 4) * 512;
    const u32 root_cluster = static_cast<u32>(get_le(bytes, 96, 4));
    const auto cluster_at = [&](u64 c) { return static_cast<usize>(heap + (c - 2) * 4096); };
    usize bitmap = 0;
    usize free_slot = 0;
    for (usize at = cluster_at(root_cluster); bytes[at] != 0; at += 32) {
        if (bytes[at] == 0x81) {
            bitmap = cluster_at(get_le(bytes, at + 20, 4));
        }
        free_slot = at + 32;
    }
    ASSERT_NE(bitmap, 0U);
    // The first free cluster after the clusters that the format uses.
    u32 next = 2;
    while ((bytes[bitmap + (next - 2) / 8] & (1U << ((next - 2) % 8))) != 0) {
        ++next;
    }
    /// Takes count clusters one after the other and sets their bits.
    const auto take = [&](u32 count) {
        const u32 first = next;
        for (u32 i = 0; i < count; ++i, ++next) {
            bytes[bitmap + (next - 2) / 8] |= static_cast<u8>(1U << ((next - 2) % 8));
        }
        return first;
    };
    const auto keep = pattern(6000, 7);
    const u32 keep_at = take(2);
    std::copy(keep.begin(), keep.end(), bytes.begin() + static_cast<std::ptrdiff_t>(cluster_at(keep_at)));
    const u32 folder_at = take(1);
    const auto inner = pattern(20000, 8);
    const u32 inner_at = take(5);
    std::copy(inner.begin(), inner.end(), bytes.begin() + static_cast<std::ptrdiff_t>(cluster_at(inner_at)));
    const auto inner_set = test::ExfatImage::entry_set(u"inner.bin", 0x20, inner_at, inner.size(), inner.size(), true);
    std::copy(inner_set.begin(), inner_set.end(), bytes.begin() + static_cast<std::ptrdiff_t>(cluster_at(folder_at)));
    const auto keep_set = test::ExfatImage::entry_set(u"keep.bin", 0x20, keep_at, keep.size(), keep.size(), true);
    std::copy(keep_set.begin(), keep_set.end(), bytes.begin() + static_cast<std::ptrdiff_t>(free_slot));
    const auto folder_set = test::ExfatImage::entry_set(u"Folder", 0x10, folder_at, 4096, 4096, true);
    std::copy(folder_set.begin(), folder_set.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(free_slot + keep_set.size()));
    put_le(bytes, 0, get_le(bytes, 0, 1), 1);
    const std::vector<u8> before = bytes;
    {
        MemorySource source(bytes, 512);
        auto v = open_exfat(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        ASSERT_EQ(all_files(v.value()).size(), 2U);
        auto plan = v.value().erase_plan("/Folder");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().folders, 1U);
        EXPECT_EQ(plan.value().files, 1U);
        ASSERT_EQ(plan.value().data.size(), 1U);
        EXPECT_EQ(plan.value().data[0].block, cluster_at(folder_at));
        EXPECT_EQ(plan.value().data[0].length, 6U * 4096U);
        test::apply_plan(bytes, plan.value(), 0);
    }
    for (u32 c = 2; c < next + 8; ++c) {
        const bool was = (before[bitmap + (c - 2) / 8] & (1U << ((c - 2) % 8))) != 0;
        const bool is = (bytes[bitmap + (c - 2) / 8] & (1U << ((c - 2) % 8))) != 0;
        EXPECT_EQ(is, was && (c < folder_at || c >= folder_at + 6)) << "cluster " << c;
    }
    MemorySource source(bytes, 512);
    auto v = open_exfat(source);
    ASSERT_TRUE(v.ok());
    auto seen = all_files(v.value());
    ASSERT_EQ(seen.size(), 1U);
    EXPECT_EQ(seen["/keep.bin"], keep);
}

/// NTFS: the clusters of a large file are written over and the file stays; a small file (60 bytes, which the writer
/// keeps in its MFT record) is in the kept list.
TEST(ErasePlan, WritesOverNtfsData) {
    MemoryDrive drive(48U << 20U);
    const std::map<std::string, std::vector<u8>> files{
        {"small.txt", pattern(60, 1)},
        {"Data/big.bin", pattern(1U << 20U, 2)},
        {"Data/keep.bin", pattern(50000, 3)},
    };
    NtfsOptions options;
    options.small_files_in_records = true;
    ASSERT_TRUE(write_ntfs(drive, 0, drive.size(), make_nodes(files), options).ok());
    std::vector<u8> bytes = drive.bytes();
    {
        MemorySource source(bytes, 512);
        auto v = open_ntfs(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        auto plan = v.value().erase_plan("/Data/big.bin");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_TRUE(plan.value().remove.empty());
        EXPECT_EQ(total(plan.value().data), 1U << 20U);
        test::apply_plan(bytes, plan.value(), 0);
        auto small = v.value().erase_plan("/small.txt");
        ASSERT_TRUE(small.ok());
        EXPECT_TRUE(small.value().data.empty());
        ASSERT_EQ(small.value().kept.size(), 1U);
        EXPECT_EQ(small.value().kept[0], "/small.txt: the data is in its MFT record");
    }
    MemorySource source(bytes, 512);
    auto v = open_ntfs(source);
    ASSERT_TRUE(v.ok());
    auto seen = all_files(v.value());
    EXPECT_EQ(seen["/Data/big.bin"], std::vector<u8>(1U << 20U, 0));
    EXPECT_EQ(seen["/Data/keep.bin"], files.at("Data/keep.bin"));
    EXPECT_EQ(seen["/small.txt"], files.at("small.txt"));
}

/// The base volume gives no plan and no free space.
TEST(ErasePlan, IsUnsupportedElsewhere) {
    struct Plain final : Volume {
        Result<std::vector<Entry>> list(const Entry& /*folder*/) override { return std::vector<Entry>{}; }
        Result<usize> read(const Entry& /*file*/, u64 /*offset*/, std::span<u8> /*out*/) override { return usize{0}; }
    } plain;
    EXPECT_EQ(plain.erase_plan("/a").error().code, ErrorCode::unsupported);
    EXPECT_EQ(plain.free_space().error().code, ErrorCode::unsupported);
}

}  // namespace
}  // namespace dc::fs
