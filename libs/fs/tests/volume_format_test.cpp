// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/partition_report.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_format.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::u16;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;
using dc::fs::FormatOptions;
using dc::fs::VolumeKind;

constexpr u64 kMiB = 1024 * 1024;

/// Reads a little-endian u32 of bytes.
u32 le32(const std::vector<u8>& b, u64 at) {
    const auto i = static_cast<dc::usize>(at);
    return static_cast<u32>(b[i]) | (static_cast<u32>(b[i + 1]) << 8U) | (static_cast<u32>(b[i + 2]) << 16U) |
           (static_cast<u32>(b[i + 3]) << 24U);
}

/// Plans exFAT with the default cluster sizes, and refuses bad sizes.
TEST(VolumeFormat, PlansExfat) {
    auto small = dc::fs::plan_exfat(64 * kMiB, 512);
    ASSERT_TRUE(small.ok());
    EXPECT_EQ(small.value().sectors_per_cluster, 8U);  // 4 KiB.
    EXPECT_EQ(small.value().fat_offset, 24U);
    EXPECT_EQ(small.value().heap_offset % 8, 0U);
    EXPECT_GE(u64{small.value().fat_sectors} * 512, (u64{small.value().clusters} + 2) * 4);
    auto large = dc::fs::plan_exfat(64ULL * 1000 * 1000 * 1000, 512);
    ASSERT_TRUE(large.ok());
    EXPECT_EQ(large.value().sectors_per_cluster * 512U, 131072U);
    EXPECT_EQ(large.value().heap_offset % large.value().sectors_per_cluster, 0U);
    EXPECT_FALSE(dc::fs::plan_exfat(512 * 1024, 512).ok());
    EXPECT_FALSE(dc::fs::plan_exfat(64 * kMiB, 512, 3000).ok());
    EXPECT_FALSE(dc::fs::plan_exfat(64 * kMiB, 8192).ok());
}

/// Writes an exFAT volume that the exFAT reader of core opens, with both boot regions and their checksum.
TEST(VolumeFormat, WritesExfat) {
    dc::fs::MemoryDrive drive(64 * kMiB);
    FormatOptions options;
    options.kind = VolumeKind::exfat;
    options.label = "SAMPLES";
    options.serial = 0xCAFE;
    auto report = dc::fs::format_volume(drive, 0, drive.size(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().cluster_bytes, 4096U);
    EXPECT_EQ(report.value().serial, 0xCAFEU);
    const auto& b = drive.bytes();
    // Sector 11 repeats the checksum of sectors 0 to 10, and sectors 12 to 23 are the same as 0 to 11.
    const u32 sum = dc::fs::exfat_boot_checksum(std::span<const u8>(b.data(), 11 * 512), 512);
    for (u32 i = 0; i < 128; ++i) {
        ASSERT_EQ(le32(b, 11 * 512 + 4 * i), sum);
    }
    EXPECT_TRUE(std::equal(b.begin(), b.begin() + 12 * 512, b.begin() + 12 * 512));
    dc::fs::MemorySource source(b, 512);
    ASSERT_TRUE(dc::fs::has_exfat(source));
    auto volume = dc::fs::open_exfat(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value().info().label, "SAMPLES");
    auto root = volume.value().list(volume.value().root());
    ASSERT_TRUE(root.ok()) << root.error().message;
    EXPECT_TRUE(root.value().empty());
    const auto probe = dc::fs::probe_volume(std::span<const u8>(b.data(), dc::fs::kProbeBytes));
    ASSERT_TRUE(probe.has_value());
    EXPECT_EQ(probe->file_system, "exFAT");
    EXPECT_EQ(probe->bytes, 64 * kMiB);
}

/// Gives an up-case table that expands to the simple upper case mapping of each of the 65,536 code units.
TEST(VolumeFormat, CompressesTheUpcaseTable) {
    u32 sum = 0;
    const auto& table = dc::fs::exfat_upcase_table(&sum);
    EXPECT_NE(sum, 0U);
    EXPECT_LT(table.size(), 8000U);
    std::vector<u16> expanded;
    for (usize i = 0; i + 1 < table.size(); i += 2) {
        const u16 unit = static_cast<u16>(table[i] | (table[i + 1] << 8U));
        if (unit == 0xFFFF && i + 3 < table.size()) {
            const u16 run = static_cast<u16>(table[i + 2] | (table[i + 3] << 8U));
            for (u32 k = 0; k < run; ++k) {
                expanded.push_back(static_cast<u16>(expanded.size()));
            }
            i += 2;
            continue;
        }
        expanded.push_back(unit);
    }
    ASSERT_EQ(expanded.size(), 65536U);
    EXPECT_EQ(expanded['a'], u16{'A'});
    EXPECT_EQ(expanded[0x00E9], u16{0x00C9});  // é to É.
    EXPECT_EQ(expanded, dc::fs::ntfs_upcase_table());
}

/// Formats three partitions of a GPT with FAT32, exFAT and NTFS, and gives each partition the type of its file system.
TEST(VolumeFormat, FormatsPartitions) {
    dc::fs::MemoryDrive drive(256 * kMiB);
    auto layout = dc::fs::PartitionLayout::make(dc::fs::PartitionScheme::gpt, drive.size()).value();
    for (int i = 0; i < 3; ++i) {
        dc::fs::LayoutEntry e;
        e.mbr_type = 0x83;
        e.sectors = 64 * kMiB / 512;
        ASSERT_TRUE(layout.add(e).ok());
    }
    const VolumeKind kinds[] = {VolumeKind::fat32, VolumeKind::exfat, VolumeKind::ntfs};
    for (u32 n = 1; n <= 3; ++n) {
        FormatOptions options;
        options.kind = kinds[n - 1];
        options.label = "PART" + std::to_string(n);
        auto typed = dc::fs::format_partition(drive, layout, n, options);
        ASSERT_TRUE(typed.ok()) << typed.error().message;
        EXPECT_EQ(dc::fs::gpt_type_text(typed.value().type_guid), "Microsoft basic data");
        EXPECT_EQ(typed.value().mbr_type, n == 1 ? 0x0C : 0x07);
        ASSERT_TRUE(layout.update(n, typed.value()).ok());
    }
    ASSERT_TRUE(dc::fs::write_partition_layout(drive, layout).ok());
    dc::fs::MemorySource source(drive.bytes(), 512);
    auto report = dc::fs::analyze_partitions(source);
    ASSERT_TRUE(report.ok());
    ASSERT_EQ(report.value().partitions.size(), 3U);
    EXPECT_EQ(report.value().partitions[0].volume->file_system, "FAT32");
    EXPECT_EQ(report.value().partitions[0].volume->label, "PART1");
    EXPECT_EQ(report.value().partitions[1].volume->file_system, "exFAT");
    EXPECT_EQ(report.value().partitions[2].volume->file_system, "NTFS");
    // The FAT32 volume has the partition start as its hidden sectors.
    EXPECT_EQ(le32(drive.bytes(), kMiB + 28), kMiB / 512);
    for (const auto& f : report.value().findings) {
        EXPECT_NE(f.level, dc::fs::FindingLevel::problem) << f.text;
        EXPECT_NE(f.code, "backup-boot-differs") << f.text;
    }
    EXPECT_EQ(dc::fs::format_partition(drive, layout, 9, {}).error().code, ErrorCode::not_found);
}

/// Refuses ranges that are not whole sectors of the drive and file systems that are too small.
TEST(VolumeFormat, RefusesBadRanges) {
    dc::fs::MemoryDrive drive(16 * kMiB);
    FormatOptions options;
    EXPECT_EQ(dc::fs::format_volume(drive, 100, kMiB, options).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::fs::format_volume(drive, 0, 32 * kMiB, options).error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(dc::fs::format_volume(drive, 0, drive.size(), options).ok());  // FAT32 needs 33 MB.
    options.kind = VolumeKind::exfat;
    options.label = "TWELVE CHARS";
    EXPECT_EQ(dc::fs::format_volume(drive, 0, drive.size(), options).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::fs::parse_volume_kind("ExFAT").value(), VolumeKind::exfat);
    EXPECT_FALSE(dc::fs::parse_volume_kind("ext4").ok());
    EXPECT_STREQ(dc::fs::to_string(VolumeKind::ntfs), "NTFS");
}

/// Gives a 32-bit little-endian value of the bytes of a memory drive.
u32 le32_at(const dc::fs::MemoryDrive& drive, u64 offset) {
    const auto* p = drive.bytes().data() + static_cast<usize>(offset);
    return u32{p[0]} | (u32{p[1]} << 8) | (u32{p[2]} << 16) | (u32{p[3]} << 24);
}

/// Formats each file system at sector 2048, copies it to sector 40960 and relocates it: the hidden sectors (FAT32 and
/// NTFS, with their backups) or PartitionOffset (exFAT, with a valid checksum) give the new start.
TEST(VolumeFormat, RelocatesVolumes) {
    for (const auto kind : {VolumeKind::fat32, VolumeKind::exfat, VolumeKind::ntfs}) {
        dc::fs::MemoryDrive drive(128 * kMiB);
        const u64 bytes = 40 * kMiB;
        FormatOptions options;
        options.kind = kind;
        options.hidden_sectors = 2048;
        ASSERT_TRUE(dc::fs::format_volume(drive, 2048 * 512, bytes, options).ok());
        std::copy_n(drive.bytes().begin() + 2048 * 512, static_cast<usize>(bytes), drive.bytes().begin() + 40960 * 512);
        auto moved = dc::fs::relocate_volume(drive, 40960, bytes / 512);
        ASSERT_TRUE(moved.ok());
        EXPECT_TRUE(moved.value()) << dc::fs::to_string(kind);
        const u64 base = 40960 * 512;
        if (kind == VolumeKind::exfat) {
            EXPECT_EQ(le32_at(drive, base + 0x40), 40960U);
            for (const u64 region : {base, base + 12 * 512}) {
                const std::span<const u8> eleven(drive.bytes().data() + static_cast<usize>(region), 11 * 512);
                EXPECT_EQ(le32_at(drive, region + 11 * 512), dc::fs::exfat_boot_checksum(eleven, 512));
            }
        } else {
            EXPECT_EQ(le32_at(drive, base + 0x1C), 40960U) << dc::fs::to_string(kind);
            const u64 backup = kind == VolumeKind::fat32 ? base + 6 * 512 : base + bytes - 512;
            EXPECT_EQ(le32_at(drive, backup + 0x1C), 40960U) << dc::fs::to_string(kind);
        }
    }
    dc::fs::MemoryDrive empty(4 * kMiB);
    EXPECT_FALSE(dc::fs::relocate_volume(empty, 0, 100).value());
}

}  // namespace
