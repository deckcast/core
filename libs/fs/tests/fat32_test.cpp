// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/fat32.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Reads a 16-bit little-endian value.
u32 get16(const u8* p) {
    return u32{p[0]} | (u32{p[1]} << 8);
}

/// Reads a 32-bit little-endian value.
u32 get32(const u8* p) {
    return get16(p) | (get16(p + 2) << 16);
}

/// Gives the 11 bytes of a short name as text.
std::string text(const std::array<char, 11>& name) {
    return std::string(name.data(), name.size());
}

/// Makes a file node whose byte i is (i * 31 + seed) mod 256.
FatNode file(std::string path, u64 size, u8 seed) {
    FatNode node;
    node.path = std::move(path);
    node.size = size;
    node.modified = DateTime{2026, 12, 13, 10, 30, 42, 0};
    node.read = [seed](u64 offset, std::span<u8> out) -> Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = static_cast<u8>((offset + i) * 31 + seed);
        }
        return {};
    };
    return node;
}

/// Checks the cluster sizes of the Microsoft table and the limits.
TEST(Fat32, Plan) {
    auto small = plan_fat32(u64{64} << 20, 512);
    ASSERT_TRUE(small.ok()) << small.error().message;
    EXPECT_EQ(small.value().cluster_bytes(), 512U);
    EXPECT_GE(small.value().clusters, 65525U);
    EXPECT_EQ(small.value().data_offset() % small.value().cluster_bytes(), 0U);

    auto mid = plan_fat32(u64{8000} << 20, 512);
    ASSERT_TRUE(mid.ok());
    EXPECT_EQ(mid.value().cluster_bytes(), 4096U);
    EXPECT_EQ(mid.value().data_offset() % 4096, 0U);
    // Each cluster has an entry in the FAT, with the two first entries.
    EXPECT_GE(u64{mid.value().fat_sectors} * 512 / 4, u64{mid.value().clusters} + 2);

    auto large = plan_fat32(u64{512} << 30, 512);
    ASSERT_TRUE(large.ok());
    EXPECT_EQ(large.value().cluster_bytes(), 32768U);

    auto four_k = plan_fat32(u64{1} << 30, 4096);
    ASSERT_TRUE(four_k.ok());
    EXPECT_EQ(four_k.value().sector_size, 4096U);

    EXPECT_FALSE(plan_fat32(u64{20} << 20, 512).ok());
    EXPECT_FALSE(plan_fat32(u64{64} << 20, 500).ok());
    EXPECT_FALSE(plan_fat32(u64{64} << 20, 512, 3000).ok());
    // 64 MiB with 4 KiB clusters has too few clusters.
    EXPECT_FALSE(plan_fat32(u64{64} << 20, 512, 4096).ok());
}

/// Checks the short names, the need for long names and the checksum.
TEST(Fat32, ShortNames) {
    EXPECT_FALSE(fat_needs_long_name("README.TXT"));
    EXPECT_FALSE(fat_needs_long_name("EFI"));
    EXPECT_TRUE(fat_needs_long_name("readme.txt"));
    EXPECT_TRUE(fat_needs_long_name("BOOTX64.EFI.OLD"));
    EXPECT_TRUE(fat_needs_long_name("LONGNAME1.TXT"));
    EXPECT_TRUE(fat_needs_long_name("A B.TXT"));
    EXPECT_EQ(text(fat_short_name("README.TXT", 0)), "README  TXT");
    EXPECT_EQ(text(fat_short_name("Long File Name.html", 1)), "LONGFI~1HTM");
    EXPECT_EQ(text(fat_short_name("Long File Name.html", 12)), "LONGF~12HTM");
    EXPECT_EQ(text(fat_short_name(".bashrc", 1)), "BASHRC~1   ");
    EXPECT_EQ(text(fat_short_name("a+b.tar.gz", 1)), "A_B_TA~1GZ ");
    EXPECT_EQ(text(fat_short_name("caf\xC3\xA9.txt", 1)), "CAF_~1  TXT");
    // The checksum of the short name that each long name entry keeps.
    const auto name = fat_short_name("README.TXT", 0);
    u8 sum = 0;
    for (const char c : name) {
        sum = static_cast<u8>(((sum & 1) << 7) + (sum >> 1) + static_cast<u8>(c));
    }
    EXPECT_EQ(fat_short_name_checksum(name), sum);
}

/// Checks the partition entries, the CHS values and the signature of an MBR.
TEST(Fat32, Mbr) {
    const std::vector<MbrPartition> parts{{0x0C, true, 2048, 129024}};
    auto mbr = make_mbr(parts, no_bios_boot_code(), 0x12345678);
    ASSERT_TRUE(mbr.ok());
    const auto& s = mbr.value();
    EXPECT_EQ(s[0], 0xCD);
    EXPECT_EQ(get32(&s[440]), 0x12345678U);
    EXPECT_EQ(s[446], 0x80);
    EXPECT_EQ(s[446 + 4], 0x0C);
    EXPECT_EQ(get32(&s[446 + 8]), 2048U);
    EXPECT_EQ(get32(&s[446 + 12]), 129024U);
    // LBA 2048 is cylinder 0, head 32, sector 33.
    EXPECT_EQ(s[447], 32);
    EXPECT_EQ(s[448], 33);
    EXPECT_EQ(s[449], 0);
    EXPECT_EQ(s[510], 0x55);
    EXPECT_EQ(s[511], 0xAA);
    const std::vector<MbrPartition> five(5);
    EXPECT_FALSE(make_mbr(five, {}, 0).ok());
}

/// Writes a volume with folders, long names and files, then reads its structures back.
TEST(Fat32, WritesVolume) {
    MemoryDrive drive(u64{65} << 20, 512, 0xEE);
    std::vector<FatNode> nodes;
    nodes.push_back(file("EFI/BOOT/BOOTX64.EFI", 100000, 1));
    nodes.push_back(file("readme.txt", 1500, 2));
    nodes.push_back(file("Folder With A Long Name/data.bin", 70000, 3));
    nodes.push_back(file("empty", 0, 4));
    FatNode folder;
    folder.path = "Empty Folder";
    folder.folder = true;
    nodes.push_back(folder);
    Fat32Options options;
    options.label = "deckcast";
    options.volume_id = 0xCAFEF00D;
    options.hidden_sectors = 2048;
    const u64 offset = u64{1} << 20;
    std::vector<f64> steps;
    auto written =
        write_fat32(drive, offset, drive.size() - offset, nodes, options, [&steps](f64 f) { steps.push_back(f); });
    ASSERT_TRUE(written.ok()) << written.error().message;
    const auto& report = written.value();
    const auto& l = report.layout;
    const u8* v = drive.bytes().data() + offset;

    // The boot sector, its copy and FSInfo.
    EXPECT_EQ(get16(v + 11), 512U);
    EXPECT_EQ(v[13], l.sectors_per_cluster);
    EXPECT_EQ(get16(v + 14), l.reserved_sectors);
    EXPECT_EQ(v[16], 2);
    EXPECT_EQ(get32(v + 28), 2048U);
    EXPECT_EQ(get32(v + 32), l.sectors);
    EXPECT_EQ(get32(v + 36), l.fat_sectors);
    EXPECT_EQ(get32(v + 44), 2U);
    EXPECT_EQ(get32(v + 67), 0xCAFEF00DU);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(v + 71), 11), "DECKCAST   ");
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(v + 82), 8), "FAT32   ");
    EXPECT_EQ(std::memcmp(v, v + 6 * 512, 512), 0);
    EXPECT_EQ(get32(v + 512), 0x41615252U);
    EXPECT_EQ(get32(v + 512 + 488), l.clusters - report.used_clusters);

    // FAT 0: the media entry, the root at cluster 2 in one cluster, and the same second FAT.
    const u8* fat = v + u64{l.reserved_sectors} * 512;
    EXPECT_EQ(get32(fat), 0x0FFFFFF8U);
    EXPECT_EQ(get32(fat + 8), 0x0FFFFFFFU);
    EXPECT_EQ(std::memcmp(fat, fat + u64{l.fat_sectors} * 512, u64{l.fat_sectors} * 512), 0);

    // The root: the label, then the long name entries and the short entry of each item.
    const u8* root = v + l.cluster_offset(2);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(root), 11), "DECKCAST   ");
    EXPECT_EQ(root[11], 0x08);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(root + 32), 11), "EFI        ");
    EXPECT_EQ(root[32 + 11], 0x10);
    // "readme.txt" has one long name entry, then the short entry README.TXT.
    EXPECT_EQ(root[64], 0x41);
    EXPECT_EQ(root[64 + 11], 0x0F);
    EXPECT_EQ(get16(root + 64 + 1), u32{'r'});
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(root + 96), 11), "README  TXT");
    EXPECT_EQ(root[64 + 13], fat_short_name_checksum(fat_short_name("readme.txt", 0)));
    EXPECT_EQ(get32(root + 96 + 28), 1500U);
    // The write date: 2026-12-13 10:30:42.
    EXPECT_EQ(get16(root + 96 + 24), ((2026U - 1980) << 9) | (12U << 5) | 13U);
    EXPECT_EQ(get16(root + 96 + 22), (10U << 11) | (30U << 5) | 21U);

    // Each file is in one run, and its data is at the place of the report. The bytes after a file are zero to
    // the end of its last sector.
    ASSERT_EQ(report.files.size(), 4U);
    for (usize i = 0; i < 3; ++i) {
        const auto& p = report.files[i];
        EXPECT_EQ(p.offset, l.cluster_offset(p.first_cluster));
        const u8 seed = static_cast<u8>(i + 1);
        bool same = true;
        for (u64 b = 0; b < p.size; ++b) {
            same = same && v[p.offset + b] == static_cast<u8>(b * 31 + seed);
        }
        EXPECT_TRUE(same) << p.path;
        const u64 clusters = (p.size + l.cluster_bytes() - 1) / l.cluster_bytes();
        const u64 last = p.first_cluster + clusters - 1;
        EXPECT_EQ(get32(fat + last * 4), 0x0FFFFFFFU) << p.path;
        EXPECT_EQ(get32(fat + p.first_cluster * 4), clusters == 1 ? 0x0FFFFFFFU : p.first_cluster + 1);
        const u64 end = p.offset + p.size;
        for (u64 b = end; b % 512 != 0; ++b) {
            ASSERT_EQ(v[b], 0) << p.path;
        }
    }
    EXPECT_EQ(report.files[3].first_cluster, 0U);
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    // The drive before the volume is not written.
    EXPECT_EQ(drive.bytes()[0], 0xEE);
}

/// Refuses names that two nodes use, files of 4 GiB, bad names, and files that do not fit.
TEST(Fat32, Refusals) {
    MemoryDrive drive(u64{40} << 20);
    const auto write = [&drive](std::vector<FatNode> nodes) { return write_fat32(drive, 0, drive.size(), nodes); };
    EXPECT_FALSE(write({file("a.txt", 1, 0), file("A.TXT", 1, 0)}).ok());
    EXPECT_FALSE(write({file("big.bin", u64{4} << 30, 0)}).ok());
    EXPECT_FALSE(write({file("a/b:c", 1, 0)}).ok());
    EXPECT_FALSE(write({file("a//b", 1, 0)}).ok());
    EXPECT_FALSE(write({file("a.txt", 1, 0), file("a.txt/b", 1, 0)}).ok());
    EXPECT_FALSE(write({file("huge.bin", u64{50} << 20, 0)}).ok());
    EXPECT_FALSE(write_fat32(drive, 100, drive.size() - 512, {}).ok());
    std::atomic<bool> cancel{true};
    auto cancelled = write_fat32(drive, 0, drive.size(), {file("a.bin", 10, 0)}, {}, {}, &cancel);
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
    // An empty volume is good.
    EXPECT_TRUE(write({}).ok());
}

/// Puts the BIOS boot code in the MBR and in the volume, and keeps the BPB. tools/bios_boot_check.py boots it.
TEST(Fat32, BiosBoot) {
    const auto mbr_code = bios_mbr_code();
    ASSERT_GT(mbr_code.size(), 0U);
    ASSERT_LE(mbr_code.size(), 440U);
    const std::vector<MbrPartition> parts{{0x0C, true, 2048, 129024}};
    auto mbr = make_mbr(parts, mbr_code, 0x12345678);
    ASSERT_TRUE(mbr.ok());
    EXPECT_TRUE(std::equal(mbr_code.begin(), mbr_code.end(), mbr.value().begin()));
    EXPECT_EQ(get32(&mbr.value()[440]), 0x12345678U);

    MemoryDrive drive(u64{40} << 20, 512, 0xEE);
    Fat32Options options;
    options.hidden_sectors = 2048;
    options.bios_boot = true;
    auto written = write_fat32(drive, 0, drive.size(), {file("bootmgr", 5000, 1)}, options);
    ASSERT_TRUE(written.ok()) << written.error().message;
    const u8* v = drive.bytes().data();
    // The jump to byte 90, the BPB, the code and the signature.
    EXPECT_EQ(v[0], 0xEB);
    EXPECT_EQ(v[1], 0x58);
    EXPECT_EQ(get16(v + 11), 512U);
    EXPECT_EQ(get32(v + 28), 2048U);
    EXPECT_EQ(v[64], 0x80);
    EXPECT_NE(v[90], 0xCD);  // Not the INT 18h code.
    EXPECT_EQ(get16(v + 510), 0xAA55U);
    // The second part at sector 2 ends with 55h AAh and has the name of the loader. The copies are the same.
    const std::string second(reinterpret_cast<const char*>(v + 2 * 512), 512);
    EXPECT_NE(second.find("BOOTMGR    "), std::string::npos);
    EXPECT_EQ(get16(v + 2 * 512 + 510), 0xAA55U);
    EXPECT_TRUE(std::equal(v, v + 3 * 512, v + 6 * 512));  // Sectors 6, 7 and 8 are copies of 0, 1 and 2.
    // The FSInfo sector stays at sector 1, and its copy at sector 7.
    EXPECT_EQ(get32(v + 512), 0x41615252U);
    EXPECT_EQ(get32(v + 7 * 512), 0x41615252U);

    // Without the option, the volume has the INT 18h code and no second part.
    ASSERT_TRUE(write_fat32(drive, 0, drive.size(), {}, {}).ok());
    EXPECT_EQ(v[90], 0xCD);
    EXPECT_EQ(get16(v + 2 * 512 + 510), 0U);
}

/// Clears the first and the last 64 KiB of a drive.
TEST(Fat32, ClearsPartitionTables) {
    MemoryDrive drive(u64{1} << 20, 512, 0xAB);
    ASSERT_TRUE(clear_partition_tables(drive).ok());
    EXPECT_EQ(drive.bytes()[0], 0);
    EXPECT_EQ(drive.bytes()[(64 << 10) - 1], 0);
    EXPECT_EQ(drive.bytes()[64 << 10], 0xAB);
    EXPECT_EQ(drive.bytes().back(), 0);
}

}  // namespace
}  // namespace dc::fs
