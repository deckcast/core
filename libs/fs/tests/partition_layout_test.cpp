// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::fs::LayoutEntry;
using dc::fs::PartitionLayout;
using dc::fs::PartitionScheme;

constexpr u64 kMiB = 1024 * 1024;

/// Gives GUIDs 01 01 ..., 02 02 ..., and so on, so that a render is the same each time.
dc::fs::TableWriteOptions fixed_guids() {
    dc::fs::TableWriteOptions options;
    auto next = std::make_shared<u8>(0);
    options.new_guid = [next] {
        std::array<u8, 16> g{};
        g.fill(++*next);
        return g;
    };
    return options;
}

/// Reads the partition table of a drive in memory.
dc::fs::PartitionTable read_back(const dc::fs::MemoryDrive& drive) {
    dc::fs::MemorySource source(drive.bytes(), 512);
    auto table = dc::fs::read_partitions(source);
    EXPECT_TRUE(table.ok());
    return table.ok() ? table.value() : dc::fs::PartitionTable{};
}

/// Makes an entry of a kind with a size.
LayoutEntry entry_of(std::string_view kind, u64 bytes, bool logical = false) {
    LayoutEntry e;
    const auto* k = dc::fs::find_partition_kind(kind);
    e.mbr_type = k->mbr_type;
    e.type_guid = *dc::fs::parse_guid(k->gpt_type);
    e.sectors = bytes / 512;
    e.logical = logical;
    return e;
}

/// Writes a new MBR with one FAT32 partition over the whole disk at 1 MiB, and reads it back.
TEST(PartitionLayout, WritesAnMbr) {
    dc::fs::MemoryDrive drive(64 * kMiB);
    auto layout = PartitionLayout::make(PartitionScheme::mbr, drive.size());
    ASSERT_TRUE(layout.ok());
    layout.value().set_disk_signature(0x12345678);
    auto fat = entry_of("fat32", 0);
    fat.bootable = true;
    auto number = layout.value().add(fat);
    ASSERT_TRUE(number.ok()) << number.error().message;
    EXPECT_EQ(number.value(), 1U);
    ASSERT_TRUE(dc::fs::write_partition_layout(drive, layout.value()).ok());
    const auto table = read_back(drive);
    EXPECT_EQ(table.scheme, PartitionScheme::mbr);
    EXPECT_EQ(table.disk_signature, 0x12345678U);
    ASSERT_EQ(table.partitions.size(), 1U);
    EXPECT_EQ(table.partitions[0].offset, kMiB);
    EXPECT_EQ(table.partitions[0].bytes, 63 * kMiB);
    EXPECT_EQ(table.partitions[0].mbr_type, 0x0C);
    EXPECT_TRUE(table.partitions[0].bootable);
    EXPECT_EQ(drive.flushes(), 1);
}

/// Writes a GPT with an EFI system partition and a named data partition, with both copies and valid CRCs.
TEST(PartitionLayout, WritesAGpt) {
    dc::fs::MemoryDrive drive(64 * kMiB);
    auto layout = PartitionLayout::make(PartitionScheme::gpt, drive.size());
    ASSERT_TRUE(layout.ok());
    EXPECT_EQ(layout.value().first_usable(), 34U);
    EXPECT_EQ(layout.value().last_usable(), 64 * kMiB / 512 - 34);
    ASSERT_TRUE(layout.value().add(entry_of("efi", 16 * kMiB)).ok());
    auto data = entry_of("fat32", 0);
    data.name = "Music ♫";
    ASSERT_TRUE(layout.value().add(data).ok());
    ASSERT_TRUE(dc::fs::write_partition_layout(drive, layout.value(), fixed_guids()).ok());
    auto table = read_back(drive);
    EXPECT_EQ(table.scheme, PartitionScheme::gpt);
    EXPECT_FALSE(table.backup_gpt);
    ASSERT_EQ(table.partitions.size(), 2U);
    EXPECT_EQ(table.partitions[0].type, "EFI system");
    EXPECT_EQ(table.partitions[0].offset, kMiB);
    EXPECT_EQ(table.partitions[0].bytes, 16 * kMiB);
    EXPECT_EQ(table.partitions[1].type, "Microsoft basic data");
    EXPECT_EQ(table.partitions[1].name, "Music ♫");
    EXPECT_EQ(table.partitions[1].offset, 17 * kMiB);
    EXPECT_EQ(table.partitions[1].offset + table.partitions[1].bytes, 63 * kMiB);
    // The GUIDs of the two partitions come first, then the disk GUID.
    EXPECT_EQ(dc::fs::guid_text(table.disk_guid), "03030303-0303-0303-0303-030303030303");
    // The protective MBR has one entry of type EEh from sector 1.
    EXPECT_EQ(drive.bytes()[446 + 4], 0xEE);
    // With the primary header destroyed, the reader takes the backup copy and gives the same partitions.
    std::fill_n(drive.bytes().begin() + 512, 512, u8{0});
    table = read_back(drive);
    EXPECT_TRUE(table.backup_gpt);
    ASSERT_EQ(table.partitions.size(), 2U);
    EXPECT_EQ(table.partitions[1].name, "Music ♫");
}

/// Puts three primary partitions and two logical ones in an MBR, with the extended boot records.
TEST(PartitionLayout, WritesLogicalPartitions) {
    dc::fs::MemoryDrive drive(64 * kMiB);
    auto layout = PartitionLayout::make(PartitionScheme::mbr, drive.size()).value();
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(layout.add(entry_of("fat32", 8 * kMiB)).ok());
    }
    // A fourth primary partition and an extended one do not fit together with logical ones later, so the next
    // partitions are logical.
    auto five = layout.add(entry_of("linux", 8 * kMiB, true));
    ASSERT_TRUE(five.ok()) << five.error().message;
    EXPECT_EQ(five.value(), 5U);
    auto six = layout.add(entry_of("swap", 0, true));
    ASSERT_TRUE(six.ok()) << six.error().message;
    EXPECT_EQ(six.value(), 6U);
    auto primary = layout.add(entry_of("fat32", kMiB));
    EXPECT_FALSE(primary.ok());
    ASSERT_TRUE(dc::fs::write_partition_layout(drive, layout).ok());
    const auto table = read_back(drive);
    ASSERT_EQ(table.partitions.size(), 5U);
    EXPECT_EQ(table.partitions[3].number, 5U);
    EXPECT_EQ(table.partitions[3].mbr_type, 0x83);
    EXPECT_EQ(table.partitions[4].number, 6U);
    EXPECT_EQ(table.partitions[4].mbr_type, 0x82);
    EXPECT_EQ(table.partitions[3].offset, layout.find(5)->first * 512);
    EXPECT_EQ(table.partitions[4].offset + table.partitions[4].bytes, 64 * kMiB);
    // The layout of the table that the reader gives is the same layout.
    auto again = PartitionLayout::from_table(table, drive.size());
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value().entries().size(), 5U);
    EXPECT_TRUE(again.value().find(6)->logical);
}

/// Refuses partitions that overlap, that are outside the usable sectors, or that the scheme has no room for.
TEST(PartitionLayout, RefusesBadPlaces) {
    auto layout = PartitionLayout::make(PartitionScheme::gpt, 64 * kMiB).value();
    auto first = entry_of("fat32", 8 * kMiB);
    first.first = 2048;
    ASSERT_TRUE(layout.add(first).ok());
    auto overlap = entry_of("fat32", 8 * kMiB);
    overlap.first = 4096;
    EXPECT_EQ(layout.add(overlap).error().code, ErrorCode::invalid_argument);
    auto early = entry_of("fat32", kMiB);
    early.first = 10;
    EXPECT_EQ(layout.add(early).error().code, ErrorCode::invalid_argument);
    auto late = entry_of("fat32", 8 * kMiB);
    late.first = 64 * kMiB / 512 - 100;
    EXPECT_EQ(layout.add(late).error().code, ErrorCode::invalid_argument);
    auto same = entry_of("fat32", kMiB);
    same.number = 1;
    EXPECT_EQ(layout.add(same).error().code, ErrorCode::conflict);
    auto named = entry_of("fat32", kMiB);
    named.name = std::string(37, 'x');
    EXPECT_EQ(layout.add(named).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(layout.entries().size(), 1U);

    auto mbr = PartitionLayout::make(PartitionScheme::mbr, 64 * kMiB).value();
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(mbr.add(entry_of("fat32", 8 * kMiB)).ok());
    }
    EXPECT_EQ(mbr.add(entry_of("fat32", 8 * kMiB)).error().code, ErrorCode::unsupported);
    EXPECT_FALSE(PartitionLayout::make(PartitionScheme::apple, 64 * kMiB).ok());
    EXPECT_FALSE(PartitionLayout::make(PartitionScheme::gpt, 64 * 1024).ok());
}

/// Resizes, moves, changes and removes partitions, and gives the free ranges between them.
TEST(PartitionLayout, ChangesPartitions) {
    auto layout = PartitionLayout::make(PartitionScheme::gpt, 64 * kMiB).value();
    ASSERT_TRUE(layout.add(entry_of("fat32", 8 * kMiB)).ok());
    ASSERT_TRUE(layout.add(entry_of("linux", 8 * kMiB)).ok());
    EXPECT_EQ(layout.find(2)->first, 9 * kMiB / 512);
    EXPECT_FALSE(layout.resize(1, 9 * kMiB / 512).ok());  // It would overlap partition 2.
    ASSERT_TRUE(layout.remove(2).ok());
    ASSERT_TRUE(layout.resize(1, 20 * kMiB / 512).ok());
    EXPECT_EQ(layout.find(1)->sectors, 20 * kMiB / 512);
    ASSERT_TRUE(layout.move(1, 4 * kMiB / 512).ok());
    auto fields = *layout.find(1);
    fields.name = "Samples";
    fields.type_guid = *dc::fs::parse_guid("0FC63DAF-8483-4772-8E79-3D69D8477DE4");
    fields.first = 0;  // The place does not change.
    ASSERT_TRUE(layout.update(1, fields).ok());
    EXPECT_EQ(layout.find(1)->name, "Samples");
    EXPECT_EQ(layout.find(1)->first, 4 * kMiB / 512);
    const auto ranges = layout.free_ranges();
    ASSERT_EQ(ranges.size(), 2U);
    EXPECT_EQ(ranges[0], std::make_pair(u64{2048}, 4 * kMiB / 512));
    EXPECT_EQ(ranges[1].first, 24 * kMiB / 512);
    EXPECT_EQ(layout.remove(9).error().code, ErrorCode::not_found);
}

/// Converts an MBR with five partitions to GPT and back: the types and the places stay.
TEST(PartitionLayout, ConvertsBetweenSchemes) {
    auto mbr = PartitionLayout::make(PartitionScheme::mbr, 64 * kMiB).value();
    ASSERT_TRUE(mbr.add(entry_of("efi", 8 * kMiB)).ok());
    ASSERT_TRUE(mbr.add(entry_of("ntfs", 8 * kMiB)).ok());
    ASSERT_TRUE(mbr.add(entry_of("linux", 8 * kMiB)).ok());
    ASSERT_TRUE(mbr.add(entry_of("swap", 8 * kMiB, true)).ok());
    ASSERT_TRUE(mbr.add(entry_of("hfsplus", 8 * kMiB, true)).ok());
    auto gpt = mbr.converted(PartitionScheme::gpt);
    ASSERT_TRUE(gpt.ok()) << gpt.error().message;
    ASSERT_EQ(gpt.value().entries().size(), 5U);
    EXPECT_EQ(dc::fs::gpt_type_text(gpt.value().find(1)->type_guid), "EFI system");
    EXPECT_EQ(dc::fs::gpt_type_text(gpt.value().find(4)->type_guid), "Linux swap");
    EXPECT_EQ(dc::fs::gpt_type_text(gpt.value().find(5)->type_guid), "Apple HFS+");
    EXPECT_EQ(gpt.value().find(5)->first, mbr.find(6)->first);
    auto back = gpt.value().converted(PartitionScheme::mbr);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().find(1)->mbr_type, 0xEF);
    EXPECT_EQ(back.value().find(5)->mbr_type, 0x82);
    EXPECT_TRUE(back.value().find(6)->logical);
}

/// Writes an MBR over a GPT and clears the GPT headers, so that the reader finds the MBR.
TEST(PartitionLayout, ClearsAnOldGpt) {
    dc::fs::MemoryDrive drive(64 * kMiB);
    auto gpt = PartitionLayout::make(PartitionScheme::gpt, drive.size()).value();
    ASSERT_TRUE(gpt.add(entry_of("fat32", 0)).ok());
    ASSERT_TRUE(dc::fs::write_partition_layout(drive, gpt, fixed_guids()).ok());
    auto mbr = gpt.converted(PartitionScheme::mbr);
    ASSERT_TRUE(mbr.ok());
    ASSERT_TRUE(dc::fs::write_partition_layout(drive, mbr.value()).ok());
    const auto table = read_back(drive);
    EXPECT_EQ(table.scheme, PartitionScheme::mbr);
    ASSERT_EQ(table.partitions.size(), 1U);
    EXPECT_EQ(table.partitions[0].mbr_type, 0x0C);
}

/// Reads GUID text in both cases and refuses other text.
TEST(PartitionLayout, ParsesGuids) {
    const auto guid = dc::fs::parse_guid("c12a7328-f81f-11d2-ba4b-00a0c93ec93b");
    ASSERT_TRUE(guid.has_value());
    EXPECT_EQ(dc::fs::guid_text(*guid), "C12A7328-F81F-11D2-BA4B-00A0C93EC93B");
    EXPECT_EQ((*guid)[0], 0x28);
    EXPECT_FALSE(dc::fs::parse_guid("C12A7328F81F11D2BA4B00A0C93EC93B").has_value());
    EXPECT_FALSE(dc::fs::parse_guid("G12A7328-F81F-11D2-BA4B-00A0C93EC93B").has_value());
    EXPECT_EQ(dc::fs::mbr_type_of_gpt_type(*guid), 0xEF);
}

}  // namespace
