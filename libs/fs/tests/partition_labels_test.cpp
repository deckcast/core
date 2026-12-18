// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/partition_report.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_format.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;
using dc::fs::LayoutEntry;
using dc::fs::PartitionLayout;
using dc::fs::PartitionScheme;
using dc::fs::PartitionTable;

constexpr u64 kMiB = 1024 * 1024;
constexpr u64 kDisk = 64 * kMiB;

/// A run of bytes of an image: a byte offset and the bytes in hexadecimal.
struct ImageRun {
    u64 offset;
    std::string_view hex;
};

#include "parted_labels.inc"

/// Makes a 64 MiB image from runs of bytes.
std::vector<u8> image_of(std::span<const ImageRun> runs) {
    std::vector<u8> image(kDisk, 0);
    for (const auto& run : runs) {
        for (usize i = 0; i + 1 < run.hex.size(); i += 2) {
            image[static_cast<usize>(run.offset) + i / 2] =
                static_cast<u8>(std::stoi(std::string(run.hex.substr(i, 2)), nullptr, 16));
        }
    }
    return image;
}

/// Reads the partition table of bytes.
PartitionTable read_table(std::vector<u8> bytes) {
    dc::fs::MemorySource source(std::move(bytes), 512);
    auto table = dc::fs::read_partitions(source);
    EXPECT_TRUE(table.ok());
    return table.ok() ? table.value() : PartitionTable{};
}

/// One partition that a test expects: the number, the first sector and the sectors.
struct Expected {
    u32 number;
    u64 first;
    u64 sectors;
};

/// Checks the partitions that the label does not keep for itself.
void expect_partitions(const PartitionTable& table, std::initializer_list<Expected> expected) {
    std::vector<const dc::fs::Partition*> parts;
    for (const auto& p : table.partitions) {
        if (!p.reserved) {
            parts.push_back(&p);
        }
    }
    ASSERT_EQ(parts.size(), expected.size()) << to_string(table.scheme);
    usize i = 0;
    for (const auto& e : expected) {
        EXPECT_EQ(parts[i]->number, e.number) << to_string(table.scheme);
        EXPECT_EQ(parts[i]->offset, e.first * 512) << to_string(table.scheme) << " " << e.number;
        EXPECT_EQ(parts[i]->bytes, e.sectors * 512) << to_string(table.scheme) << " " << e.number;
        ++i;
    }
}

/// Renders a layout on a 64 MiB drive in memory (over the bytes that it had), and gives the bytes.
std::vector<u8> render(const PartitionLayout& layout, std::vector<u8> before = {}) {
    dc::fs::MemoryDrive drive(kDisk);
    dc::fs::TableWriteOptions options;
    if (!before.empty()) {
        drive.bytes() = before;
        options.previous.assign(before.begin(), before.begin() + 256 * 1024);
    }
    auto written = dc::fs::write_partition_layout(drive, layout, options);
    EXPECT_TRUE(written.ok()) << (written.ok() ? "" : written.error().message);
    return drive.bytes();
}

/// Writes an image for a check with GNU Parted when DC_PARTED_OUT names a folder.
void keep_for_parted(std::string_view name, const std::vector<u8>& bytes) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, "DC_PARTED_OUT") != 0 || buffer == nullptr) {
        return;
    }
    const std::string folder(buffer);
    std::free(buffer);
#else
    const char* value = std::getenv("DC_PARTED_OUT");  // NOLINT(concurrency-mt-unsafe): read by one test thread.
    if (value == nullptr) {
        return;
    }
    const std::string folder(value);
#endif
    std::ofstream out(folder + "/" + std::string(name) + ".img", std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Reads a table, makes a layout of it, renders the layout over the same bytes, and checks that the table is the
/// same.
void expect_round_trip(const std::vector<u8>& image, std::string_view name) {
    const auto table = read_table(image);
    auto layout = PartitionLayout::from_table(table, kDisk);
    ASSERT_TRUE(layout.ok()) << name << ": " << layout.error().message;
    const auto again = read_table(render(layout.value(), image));
    EXPECT_EQ(again.scheme, table.scheme) << name;
    ASSERT_EQ(again.partitions.size(), table.partitions.size()) << name;
    for (usize i = 0; i < table.partitions.size(); ++i) {
        EXPECT_EQ(again.partitions[i].offset, table.partitions[i].offset) << name;
        EXPECT_EQ(again.partitions[i].bytes, table.partitions[i].bytes) << name;
        EXPECT_EQ(again.partitions[i].type, table.partitions[i].type) << name;
        EXPECT_EQ(again.partitions[i].name, table.partitions[i].name) << name;
    }
}

/// Reads the Apple partition map of GNU Parted: the map is entry 1, the gaps are free entries.
TEST(PartitionLabels, ReadsTheAppleMapOfGnuParted) {
    const auto image = image_of(kAppleRuns);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::apple);
    ASSERT_FALSE(table.partitions.empty());
    EXPECT_TRUE(table.partitions[0].reserved);
    EXPECT_EQ(table.partitions[0].type, "Apple_partition_map");
    expect_partitions(table, {{2, 2048, 16384}, {3, 18432, 16384}, {4, 34816, 32768}});
    EXPECT_EQ(table.partitions[1].name, "data");
    EXPECT_EQ(table.partitions[3].type, "Apple_HFS");
    expect_round_trip(image, "apple");
}

/// Reads the BSD label of GNU Parted at byte 64 of sector 0.
TEST(PartitionLabels, ReadsTheBsdLabelOfGnuParted) {
    const auto image = image_of(kBsdRuns);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::bsd);
    EXPECT_TRUE(table.checksum_ok);
    expect_partitions(table, {{1, 2048, 16384}, {2, 18432, 16384}, {3, 34816, 32768}});
    EXPECT_EQ(table.partitions[1].type, "swap");
    expect_round_trip(image, "bsd");
}

/// Reads the Sun label of GNU Parted, with its geometry and the whole disk in slot 3.
TEST(PartitionLabels, ReadsTheSunLabelOfGnuParted) {
    const auto image = image_of(kSunRuns);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::sun);
    EXPECT_TRUE(table.checksum_ok);
    EXPECT_EQ(table.heads, 4U);
    EXPECT_EQ(table.track_sectors, 32U);
    expect_partitions(table, {{1, 2048, 16384}, {2, 18432, 16384}, {4, 34816, 32768}});
    EXPECT_EQ(table.partitions[1].type, "Linux swap");
    expect_round_trip(image, "sun");

    auto bad = image;
    bad[100] ^= 0xFF;  // In the text of the label, which the checksum covers.
    EXPECT_FALSE(read_table(bad).checksum_ok);
    dc::fs::MemorySource source(bad, 512);
    auto report = dc::fs::analyze_partitions(source);
    ASSERT_TRUE(report.ok());
    EXPECT_TRUE(std::any_of(report.value().findings.begin(), report.value().findings.end(),
                            [](const auto& f) { return f.code == "label-checksum"; }));
    EXPECT_EQ(report.value().map.front().kind, dc::fs::RegionKind::table);
}

/// Reads the SGI volume header of GNU Parted: slot 9 is the volume header.
TEST(PartitionLabels, ReadsTheSgiHeaderOfGnuParted) {
    const auto image = image_of(kSgiRuns);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::sgi);
    EXPECT_TRUE(table.checksum_ok);
    expect_partitions(table, {{1, 6144, 12288}, {2, 18432, 16384}});
    const auto header =
        std::find_if(table.partitions.begin(), table.partitions.end(), [](const auto& p) { return p.reserved; });
    ASSERT_NE(header, table.partitions.end());
    EXPECT_EQ(header->number, 9U);
    EXPECT_EQ(header->bytes, 4096U * 512);
    expect_round_trip(image, "sgi");
}

/// Reads the Amiga RDB of GNU Parted, with the DOS types and the device names.
TEST(PartitionLabels, ReadsTheAmigaRdbOfGnuParted) {
    const auto image = image_of(kAmigaRuns);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::amiga);
    EXPECT_TRUE(table.checksum_ok);
    expect_partitions(table, {{1, 2048, 16384}, {2, 18432, 16384}});
    EXPECT_EQ(table.partitions[0].name, "DH0");
    EXPECT_EQ(table.partitions[1].type, "FAT32");
    expect_round_trip(image, "amiga");
}

/// Reads the Atari root sector of GNU Parted, with two logical partitions behind an XGM entry.
TEST(PartitionLabels, ReadsTheAtariTableOfGnuParted) {
    const auto image = image_of(kAtariRuns);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::atari);
    expect_partitions(table, {{1, 2048, 16384}, {2, 18432, 16384}, {5, 36864, 24576}, {6, 63488, 18432}});
    EXPECT_TRUE(table.partitions[2].logical);
    EXPECT_EQ(table.partitions[0].type_id, "GEM");  // FAT16 under 32 MiB.
    expect_round_trip(image, "atari");
}

/// Reads the PC-98 table of GNU Parted, with the geometry that GNU Parted gives an image file.
TEST(PartitionLabels, ReadsThePc98TableOfGnuParted) {
    const auto image = image_of(kPc98Runs);
    const auto table = read_table(image);
    EXPECT_EQ(table.scheme, PartitionScheme::pc98);
    expect_partitions(table, {{1, 2048, 16384}, {2, 18432, 16384}});
    EXPECT_EQ(table.partitions[1].type, "FAT32");
    expect_round_trip(image, "pc98");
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

/// Makes a new table of each scheme with three partitions, writes it, and reads it back.
TEST(PartitionLabels, WritesEachScheme) {
    for (const auto scheme : {PartitionScheme::mbr, PartitionScheme::gpt, PartitionScheme::apple, PartitionScheme::bsd,
                              PartitionScheme::sun, PartitionScheme::sgi, PartitionScheme::amiga,
                              PartitionScheme::atari, PartitionScheme::pc98}) {
        const std::string name = to_string(scheme);
        auto made = PartitionLayout::make(scheme, kDisk);
        ASSERT_TRUE(made.ok()) << name << ": " << made.error().message;
        auto layout = std::move(made).value();
        for (const auto& [kind, bytes] :
             {std::pair{"fat32", 8 * kMiB}, std::pair{"linux", 8 * kMiB}, std::pair{"swap", 16 * kMiB}}) {
            auto entry = entry_of(kind, bytes);
            entry.name = layout.scheme() == PartitionScheme::amiga ? std::string("DH") + kind[0] : "";
            auto added = layout.add(entry);
            ASSERT_TRUE(added.ok()) << name << ": " << added.error().message;
        }
        EXPECT_EQ(layout.type_text(layout.entries()[0]).empty(), false) << name;
        const auto bytes = render(layout);
        keep_for_parted(name.substr(0, name.find(' ')), bytes);
        const auto table = read_table(bytes);
        EXPECT_EQ(table.scheme, scheme) << name;
        std::vector<std::pair<u64, u64>> got;
        for (const auto& p : table.partitions) {
            if (!p.reserved) {
                got.emplace_back(p.offset / 512, p.bytes / 512);
            }
        }
        std::vector<std::pair<u64, u64>> want;
        for (const auto& e : layout.entries()) {
            want.emplace_back(e.first, e.sectors);
        }
        EXPECT_EQ(got, want) << name;
        auto again = PartitionLayout::from_table(table, kDisk);
        ASSERT_TRUE(again.ok()) << name << ": " << again.error().message;
        EXPECT_EQ(again.value().entries().size(), layout.entries().size()) << name;
    }
}

/// Writes Atari logical partitions behind an XGM entry, and the ICD entries for more than four primary partitions.
TEST(PartitionLabels, WritesAtariXgmAndIcd) {
    auto xgm = PartitionLayout::make(PartitionScheme::atari, kDisk).value();
    ASSERT_TRUE(xgm.add(entry_of("fat16", 8 * kMiB)).ok());
    ASSERT_TRUE(xgm.add(entry_of("linux", 8 * kMiB)).ok());
    ASSERT_TRUE(xgm.add(entry_of("fat32", 8 * kMiB, true)).ok());
    ASSERT_TRUE(xgm.add(entry_of("swap", 8 * kMiB, true)).ok());
    const auto bytes = render(xgm);
    keep_for_parted("Atari-xgm", bytes);
    const auto table = read_table(bytes);
    ASSERT_EQ(table.scheme, PartitionScheme::atari);
    expect_partitions(table, {{1, 2048, 16384}, {2, 18432, 16384}, {5, 36864, 16384}, {6, 55296, 16384}});
    EXPECT_EQ(table.partitions[0].type_id, "GEM");
    EXPECT_EQ(table.partitions[2].type_id, "F32");

    auto icd = PartitionLayout::make(PartitionScheme::atari, kDisk).value();
    for (int i = 0; i < 6; ++i) {
        auto added = icd.add(entry_of("linux", 4 * kMiB));
        ASSERT_TRUE(added.ok()) << added.error().message;
    }
    EXPECT_EQ(icd.entries().back().number, 6U);
    const auto icd_table = read_table(render(icd));
    EXPECT_EQ(icd_table.partitions.size(), 6U);
    EXPECT_FALSE(icd.add(entry_of("linux", 4 * kMiB, true)).ok());  // ICD and XGM do not go together.
}

/// Converts an MBR with a FAT32 and a Linux partition to each scheme, and keeps the types.
TEST(PartitionLabels, ConvertsToEachScheme) {
    auto mbr = PartitionLayout::make(PartitionScheme::mbr, kDisk).value();
    auto fat = entry_of("fat32", 8 * kMiB);
    fat.first = 8192;
    ASSERT_TRUE(mbr.add(fat).ok());
    auto linux = entry_of("linux", 8 * kMiB);
    linux.first = 32768;
    ASSERT_TRUE(mbr.add(linux).ok());
    for (const auto scheme :
         {PartitionScheme::gpt, PartitionScheme::apple, PartitionScheme::bsd, PartitionScheme::sun,
          PartitionScheme::sgi, PartitionScheme::amiga, PartitionScheme::atari, PartitionScheme::pc98}) {
        auto converted = mbr.converted(scheme);
        ASSERT_TRUE(converted.ok()) << to_string(scheme) << ": " << converted.error().message;
        const auto& entries = converted.value().entries();
        ASSERT_EQ(entries.size(), 2U);
        EXPECT_EQ(entries[0].mbr_type, 0x0C) << to_string(scheme);
        EXPECT_EQ(entries[1].mbr_type, 0x83) << to_string(scheme);
        const auto table = read_table(render(converted.value()));
        EXPECT_EQ(table.scheme, scheme);
        auto back = converted.value().converted(PartitionScheme::mbr);
        ASSERT_TRUE(back.ok()) << to_string(scheme);
        EXPECT_EQ(back.value().entries()[0].mbr_type, 0x0C) << to_string(scheme);
    }
    const auto sun = mbr.converted(PartitionScheme::sun).value();
    EXPECT_EQ(sun.type_text(sun.entries()[1]), "Linux");
}

/// Keeps partitions of a scheme with cylinders on whole cylinders, and checks a new geometry.
TEST(PartitionLabels, UsesCylinders) {
    auto layout = PartitionLayout::make(PartitionScheme::amiga, kDisk).value();
    EXPECT_EQ(layout.cylinder_sectors(), 128U);
    EXPECT_EQ(layout.alignment(), 2048U);
    auto entry = entry_of("linux", 1000 * 512);
    auto added = layout.add(entry);
    ASSERT_TRUE(added.ok());
    EXPECT_EQ(layout.entries()[0].sectors % 128, 0U);
    EXPECT_FALSE(layout.set_geometry(16, 63).ok());  // The partition is not on cylinders of 1008 sectors.
    EXPECT_TRUE(layout.set_geometry(16, 32).ok());
    EXPECT_EQ(layout.cylinder_sectors(), 512U);
    EXPECT_FALSE(PartitionLayout::make(PartitionScheme::mbr, kDisk).value().set_geometry(4, 32).ok());
    auto bad = layout;
    EXPECT_FALSE(bad.move(layout.entries()[0].number, layout.entries()[0].first + 1).ok());
}

/// Refuses numbers that the label keeps for itself and too many partitions.
TEST(PartitionLabels, KeepsTheReservedSlots) {
    auto sun = PartitionLayout::make(PartitionScheme::sun, kDisk).value();
    auto whole = entry_of("linux", kMiB);
    whole.number = 3;
    EXPECT_FALSE(sun.add(whole).ok());
    for (int i = 0; i < 7; ++i) {
        ASSERT_TRUE(sun.add(entry_of("linux", kMiB)).ok());
    }
    EXPECT_EQ(sun.find(3), nullptr);
    EXPECT_FALSE(sun.add(entry_of("linux", kMiB)).ok());

    auto apple = PartitionLayout::make(PartitionScheme::apple, kDisk).value();
    auto first = apple.add(entry_of("hfsplus", kMiB));
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(first.value(), 2U);
    EXPECT_EQ(apple.type_text(apple.entries()[0]), "Apple_HFS");
}

/// Gives a label type that agrees with a new file system: with_volume_type() clears the old type of the label.
TEST(PartitionLabels, TakesTheTypeOfANewFileSystem) {
    for (const auto scheme : {PartitionScheme::apple, PartitionScheme::amiga, PartitionScheme::atari}) {
        auto layout = PartitionLayout::make(scheme, kDisk).value();
        const auto number = layout.add(entry_of("linux", 4 * kMiB));
        ASSERT_TRUE(number.ok()) << dc::fs::to_string(scheme);
        const std::string before = layout.type_text(*layout.find(number.value()));
        auto typed = dc::fs::with_volume_type(*layout.find(number.value()), dc::fs::VolumeKind::fat32);
        ASSERT_TRUE(layout.update(number.value(), typed).ok());
        const auto* entry = layout.find(number.value());
        EXPECT_EQ(entry->mbr_type, 0x0C) << dc::fs::to_string(scheme);
        EXPECT_NE(layout.type_text(*entry), before) << dc::fs::to_string(scheme);
    }
}

/// Reads an MBR with no partitions as an empty MBR table, and a FAT boot sector with no partitions as no table.
TEST(PartitionLabels, ReadsAnEmptyMbr) {
    std::vector<u8> disk(kDisk, 0);
    disk[510] = 0x55;
    disk[511] = 0xAA;
    {
        dc::fs::MemorySource source(disk, 512);
        auto table = dc::fs::read_partitions(source);
        ASSERT_TRUE(table.ok());
        EXPECT_EQ(table.value().scheme, PartitionScheme::mbr);
        EXPECT_TRUE(table.value().partitions.empty());
    }
    disk[0] = 0xEB;
    disk[1] = 0x58;
    disk[2] = 0x90;
    disk[12] = 0x02;  // 512 bytes per sector.
    dc::fs::MemorySource source(disk, 512);
    EXPECT_EQ(dc::fs::read_partitions(source).value().scheme, PartitionScheme::none);
}

}  // namespace
