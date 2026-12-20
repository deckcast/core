// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "exfat_util.hpp"
#include "le_bytes.hpp"

#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>
#include <deckcast/fs/volume_format.hpp>
#include <deckcast/fs/volume_writer.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {
namespace {

using detail::le16;
using detail::le32;
using detail::le64;
using detail::put_le16;
using detail::put_le32;

constexpr u64 kMiB = u64{1} << 20U;

/// Gives bytes of a pattern that depends on the seed.
std::vector<u8> pattern(usize size, u32 seed) {
    std::vector<u8> out(size);
    u32 x = seed * 2654435761U + 1;
    for (auto& b : out) {
        x = x * 1103515245U + 12345U;
        b = static_cast<u8>(x >> 16U);
    }
    return out;
}

/// Adds a tree to a volume on a drive with the volume writer: folders, long names, an accented name, an empty file,
/// a large file and a folder of 80 files, then deletes some files.
void fill(MemoryDrive& drive, bool small) {
    auto writer = open_volume_writer(drive, 0, drive.size());
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    VolumeWriter& w = *writer.value();
    ASSERT_TRUE(w.make_folder("/Music/Live", {}, true).ok());
    ASSERT_TRUE(w.add_file("/README.TXT", pattern(100, 1)).ok());
    ASSERT_TRUE(w.add_file("/Music/Live/Track 01 - Intro.flac", pattern(small ? 20000 : 300000, 2)).ok());
    ASSERT_TRUE(w.add_file("/Music/\xC3\x9cn\xC3\xAF c\xC3\xB6"
                           "d\xC3\xA9.txt",
                           pattern(5000, 3))
                    .ok());
    ASSERT_TRUE(w.add_file("/empty.dat", {}).ok());
    ASSERT_TRUE(w.add_file("/big.bin", pattern(small ? 100000 : static_cast<usize>(2 * kMiB + 17), 4)).ok());
    ASSERT_TRUE(w.make_folder("/Many").ok());
    for (u32 i = 0; i < 80; ++i) {
        ASSERT_TRUE(w.add_file("/Many/File with a long name " + std::to_string(i) + ".bin", pattern(500 + i, i)).ok());
    }
    for (u32 i = 0; i < 80; i += 3) {
        ASSERT_TRUE(w.remove("/Many/File with a long name " + std::to_string(i) + ".bin").ok());
    }
    ASSERT_TRUE(w.flush().ok());
}

/// Makes a filled volume of a kind with format_volume() and the volume writer.
std::vector<u8> made_volume(VolumeKind kind) {
    MemoryDrive drive(48 * kMiB);
    FormatOptions options;
    options.kind = kind;
    options.label = "CHECK";
    EXPECT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
    fill(drive, false);
    return drive.bytes();
}

/// Makes a filled FAT12 floppy of 1.44 MB.
std::vector<u8> made_floppy() {
    auto image = make_floppy_image(*find_floppy_format("1.44 MB"), {"FLOPPY", 0x1234, "MSDOS5.0"});
    EXPECT_TRUE(image.ok());
    MemoryDrive drive(image.value().size());
    EXPECT_TRUE(drive.write(0, image.value()).ok());
    fill(drive, true);
    return drive.bytes();
}

/// Checks bytes as a volume.
ConsistencyReport checked(const std::vector<u8>& bytes) {
    MemorySource source(bytes, 512);
    auto report = check_volume(source);
    EXPECT_TRUE(report.ok()) << report.error().message;
    return report.ok() ? std::move(report).value() : ConsistencyReport{};
}

/// Gives the count of a code in a report.
u64 count_of(const ConsistencyReport& report, std::string_view code) {
    for (const auto& [c, n] : report.counts) {
        if (c == code) {
            return n;
        }
    }
    return 0;
}

/// Gives the text of a report for a failed test.
std::string text_of(const ConsistencyReport& report) {
    return consistency_report_text(report);
}

/// Finds bytes in a volume; it fails the test when they are not there.
usize find(const std::vector<u8>& bytes, std::string_view what, usize from = 0) {
    const auto it =
        std::search(bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes.end(), what.begin(), what.end());
    EXPECT_NE(it, bytes.end()) << "not found: " << what;
    return it == bytes.end() ? 0 : static_cast<usize>(it - bytes.begin());
}

/// Gives the UTF-16LE bytes of ASCII text.
std::string utf16(std::string_view ascii) {
    std::string out;
    for (const char c : ascii) {
        out += c;
        out += '\0';
    }
    return out;
}

/// The places of a FAT32 volume.
struct Fat32Places {
    usize sector{0};
    usize fat{0};
    usize fat_bytes{0};
    usize heap{0};
    usize cluster{0};
};

/// Reads the places of a FAT32 volume from its boot sector.
Fat32Places fat32_places(const std::vector<u8>& b) {
    Fat32Places p;
    p.sector = le16(b.data() + 11);
    p.cluster = p.sector * b[13];
    p.fat = le16(b.data() + 14) * p.sector;
    p.fat_bytes = usize{le32(b.data() + 36)} * p.sector;
    p.heap = p.fat + b[16] * p.fat_bytes;
    return p;
}

/// The volumes of the writers: they must be clean, without warnings.
TEST(FatCheck, VolumesOfTheWritersAreClean) {
    for (const auto& [name, bytes] :
         {std::pair{"FAT12", made_floppy()}, std::pair{"FAT32", made_volume(VolumeKind::fat32)},
          std::pair{"exFAT", made_volume(VolumeKind::exfat)}}) {
        const auto report = checked(bytes);
        EXPECT_EQ(report.file_system, name);
        EXPECT_TRUE(report.clean()) << text_of(report);
        EXPECT_EQ(report.count(FindingLevel::warning), 0U) << text_of(report);
        EXPECT_EQ(report.stats.files, 53U + 5U) << name;  // 80 files less 27 deleted, and 5 other files.
    }
}

/// Damages a FAT32 volume in known ways; each must give its code.
TEST(FatCheck, FindsFat32Damage) {
    const auto good = made_volume(VolumeKind::fat32);
    const auto p = fat32_places(good);
    const usize big = find(good, "BIG     BIN");
    const usize big_cluster = (usize{le16(good.data() + big + 20)} << 16U) | le16(good.data() + big + 26);

    {
        auto b = good;
        b[p.fat + p.fat_bytes + 4 * big_cluster] ^= 0x01;
        EXPECT_GT(count_of(checked(b), "fat-copies-differ"), 0U);
    }
    {
        auto b = good;
        put_le32(b.data() + big + 28, le32(b.data() + big + 28) * 4);
        EXPECT_GT(count_of(checked(b), "chain-short"), 0U);
    }
    {
        auto b = good;
        put_le32(b.data() + big + 28, 100);
        EXPECT_GT(count_of(checked(b), "chain-long"), 0U);
    }
    {
        // The second cluster of big.bin points back to the first, in both FATs.
        auto b = good;
        const usize second = le32(b.data() + p.fat + 4 * big_cluster) & 0x0FFFFFFFU;
        for (usize copy = 0; copy < 2; ++copy) {
            put_le32(b.data() + p.fat + copy * p.fat_bytes + 4 * second, static_cast<u32>(big_cluster));
        }
        EXPECT_GT(count_of(checked(b), "chain-loop"), 0U);
    }
    {
        // README.TXT starts at the first cluster of big.bin.
        auto b = good;
        const usize readme = find(b, "README  TXT");
        std::memcpy(b.data() + readme + 20, b.data() + big + 20, 2);
        std::memcpy(b.data() + readme + 26, b.data() + big + 26, 2);
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "cross-link"), 0U) << text_of(r);
    }
    {
        auto b = good;
        const usize dotdot = find(b, "..         \x10", p.heap);
        b[dotdot + 26] ^= 0x01;
        EXPECT_GT(count_of(checked(b), "dot-entry"), 0U);
    }
    {
        // A short name that its long name records no longer agree with.
        auto b = good;
        const usize lfn = find(b, utf16("Track"), p.heap) - 1;  // The record with the first 13 characters.
        const usize short_record = lfn + 32;
        ASSERT_NE(b[short_record + 11] & 0x0F, 0x0F);
        b[short_record + 5] ^= 0x01;
        EXPECT_GT(count_of(checked(b), "lfn-checksum"), 0U);
    }
    {
        auto b = good;
        b[6 * p.sector + 67] ^= 0xFF;
        EXPECT_GT(count_of(checked(b), "boot-backup-differs"), 0U);
    }
    {
        auto b = good;
        put_le32(b.data() + p.sector + 488, le32(b.data() + p.sector + 488) + 5);
        EXPECT_GT(count_of(checked(b), "fsinfo-free-count"), 0U);
    }
    {
        // The clean shutdown bit of FAT entry 1.
        auto b = good;
        b[p.fat + 7] &= 0xF7;
        EXPECT_GT(count_of(checked(b), "volume-dirty"), 0U);
    }
    {
        // A free cluster near the end gets an end mark in both FATs: lost.
        auto b = good;
        const usize clusters = (usize{le32(b.data() + 32)} * p.sector - p.heap) / p.cluster;
        const usize entry = clusters + 2 - 10;
        for (usize copy = 0; copy < 2; ++copy) {
            put_le32(b.data() + p.fat + copy * p.fat_bytes + 4 * entry, 0x0FFFFFFF);
        }
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "bitmap-lost"), 0U) << text_of(r);
        EXPECT_TRUE(r.clean());
    }
}

/// Damages a FAT12 floppy: the FAT12 entries have 12 bits.
TEST(FatCheck, FindsFat12Damage) {
    const auto good = made_floppy();
    const usize big = find(good, "BIG     BIN");
    auto b = good;
    put_le32(b.data() + big + 28, le32(b.data() + big + 28) * 3);
    const auto r = checked(b);
    EXPECT_EQ(r.file_system, "FAT12");
    EXPECT_GT(count_of(r, "chain-short"), 0U) << text_of(r);
}

/// The places of an exFAT volume.
struct ExfatPlaces {
    usize sector{0};
    usize cluster{0};
    usize heap{0};
    usize root{0};
    usize bitmap{0};
    usize upcase{0};
};

/// Reads the places of an exFAT volume from its boot sector and its root folder.
ExfatPlaces exfat_places(const std::vector<u8>& b) {
    ExfatPlaces p;
    p.sector = usize{1} << b[108];
    p.cluster = p.sector << b[109];
    p.heap = usize{le32(b.data() + 88)} * p.sector;
    p.root = p.heap + (usize{le32(b.data() + 96)} - 2) * p.cluster;
    for (usize at = p.root; at < p.root + p.cluster; at += 32) {
        if (b[at] == 0x81) {
            p.bitmap = p.heap + (usize{le32(b.data() + at + 20)} - 2) * p.cluster;
        } else if (b[at] == 0x82) {
            p.upcase = p.heap + (usize{le32(b.data() + at + 20)} - 2) * p.cluster;
        }
    }
    return p;
}

/// Damages an exFAT volume in known ways; each must give its code.
TEST(FatCheck, FindsExfatDamage) {
    const auto good = made_volume(VolumeKind::exfat);
    const auto p = exfat_places(good);
    ASSERT_NE(p.bitmap, 0U);
    ASSERT_NE(p.upcase, 0U);
    {
        auto b = good;
        b[100] ^= 0xFF;
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "boot-checksum"), 0U) << text_of(r);
        EXPECT_GT(count_of(r, "boot-backup-differs"), 0U);
    }
    {
        // The flags are not in the checksum.
        auto b = good;
        b[106] |= 0x02;
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "volume-dirty"), 0U);
        EXPECT_EQ(count_of(r, "boot-checksum"), 0U);
    }
    {
        auto b = good;
        b[find(b, utf16("README"), p.heap)] ^= 0x01;
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "set-checksum"), 0U) << text_of(r);
        EXPECT_GT(count_of(r, "name-hash"), 0U);
    }
    {
        // A name hash that is wrong, with a set checksum that agrees.
        auto b = good;
        const usize name = find(b, utf16("README"), p.heap) - 2;
        const usize file = name - 64;
        ASSERT_EQ(b[file], 0x85);
        b[name - 32 + 4] ^= 0x01;
        const usize set_bytes = (1 + usize{b[file + 1]}) * 32;
        put_le16(b.data() + file + 2, detail::exfat_set_checksum(std::span<const u8>(b.data() + file, set_bytes)));
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "name-hash"), 0U) << text_of(r);
        EXPECT_EQ(count_of(r, "set-checksum"), 0U);
    }
    {
        auto b = good;
        b[p.bitmap] = 0;
        EXPECT_GT(count_of(checked(b), "bitmap-free-in-use"), 0U);
    }
    {
        auto b = good;
        b[p.bitmap + static_cast<usize>(48 * kMiB) / p.cluster / 8 - 8] = 0xFF;
        const auto r = checked(b);
        EXPECT_GT(count_of(r, "bitmap-lost"), 0U) << text_of(r);
    }
    {
        auto b = good;
        b[p.upcase + 10] ^= 0x01;
        EXPECT_GT(count_of(checked(b), "upcase-checksum"), 0U);
    }
    {
        // A valid data length past the data length.
        auto b = good;
        const usize name = find(b, utf16("big.bin"), p.heap) - 2;
        const usize stream = name - 32;
        const usize file = stream - 32;
        ASSERT_EQ(b[stream], 0xC0);
        detail::put_le64(b.data() + stream + 8, le64(b.data() + stream + 24) + 1);
        const usize set_bytes = (1 + usize{b[file + 1]}) * 32;
        put_le16(b.data() + file + 2, detail::exfat_set_checksum(std::span<const u8>(b.data() + file, set_bytes)));
        EXPECT_GT(count_of(checked(b), "stream-sizes"), 0U);
    }
}

/// Random bytes in the metadata of FAT and exFAT volumes must not stop the check or read outside the source.
TEST(FatCheck, SurvivesDamagedVolumes) {
    std::mt19937 random(2027);
    for (const auto& good : {made_volume(VolumeKind::fat32), made_volume(VolumeKind::exfat), made_floppy()}) {
        for (int round = 0; round < 30; ++round) {
            auto bytes = good;
            const usize area = std::min<usize>(bytes.size(), round % 3 == 0 ? bytes.size() : usize{2} << 20U);
            for (int i = 0; i < 60; ++i) {
                bytes[random() % area] = static_cast<u8>(random());
            }
            MemorySource source(bytes, 512);
            (void)check_volume(source);
        }
    }
}

}  // namespace
}  // namespace dc::fs
