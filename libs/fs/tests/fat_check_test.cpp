// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "exfat_util.hpp"
#include "le_bytes.hpp"

#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>
#include <deckcast/fs/volume_format.hpp>
#include <deckcast/fs/volume_writer.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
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

/// One kind of damage: the code that the check must give and the change of the bytes of a good volume.
struct Damage {
    const char* code;                             ///< The code that the check gives for the damage.
    std::function<void(std::vector<u8>&)> apply;  ///< Damages the bytes of a volume.
};

/// The damage kinds of a FAT32 volume of made_volume(): the FindsFat32Damage and RepairsFat32Damage tests use them.
std::vector<Damage> fat32_damage(const std::vector<u8>& good) {
    const auto p = fat32_places(good);
    const usize big = find(good, "BIG     BIN");
    const usize big_cluster = (usize{le16(good.data() + big + 20)} << 16U) | le16(good.data() + big + 26);
    const usize second = le32(good.data() + p.fat + 4 * big_cluster) & 0x0FFFFFFFU;
    const usize clusters = (usize{le32(good.data() + 32)} * p.sector - p.heap) / p.cluster;
    return {
        {"fat-copies-differ", [=](auto& b) { b[p.fat + p.fat_bytes + 4 * big_cluster] ^= 0x01; }},
        {"chain-short", [=](auto& b) { put_le32(b.data() + big + 28, le32(b.data() + big + 28) * 4); }},
        {"chain-long", [=](auto& b) { put_le32(b.data() + big + 28, 100); }},
        {"chain-loop",
         [=](auto& b) {
             // The second cluster of big.bin points back to the first, in both FATs.
             for (usize copy = 0; copy < 2; ++copy) {
                 put_le32(b.data() + p.fat + copy * p.fat_bytes + 4 * second, static_cast<u32>(big_cluster));
             }
         }},
        {"chain-free",
         [=](auto& b) {
             // The second cluster of big.bin is free in both FATs.
             for (usize copy = 0; copy < 2; ++copy) {
                 put_le32(b.data() + p.fat + copy * p.fat_bytes + 4 * second, 0);
             }
         }},
        {"cross-link",
         [=](auto& b) {
             // README.TXT starts at the first cluster of big.bin.
             const usize readme = find(b, "README  TXT");
             std::memcpy(b.data() + readme + 20, b.data() + big + 20, 2);
             std::memcpy(b.data() + readme + 26, b.data() + big + 26, 2);
         }},
        {"dot-entry",
         [=](auto& b) {
             const usize dotdot = find(b, "..         \x10", p.heap);
             b[dotdot + 26] ^= 0x01;
         }},
        {"lfn-checksum",
         [=](auto& b) {
             // A short name that its long name records no longer agree with.
             const usize lfn = find(b, utf16("Track"), p.heap) - 1;  // The record with the first 13 characters.
             b[lfn + 32 + 5] ^= 0x01;
         }},
        {"name-duplicate",
         [=](auto& b) {
             // README.TXT gets the short name of big.bin.
             std::memcpy(b.data() + find(b, "README  TXT"), "BIG     BIN", 11);
         }},
        {"boot-backup-differs", [=](auto& b) { b[6 * p.sector + 67] ^= 0xFF; }},
        {"fsinfo-free-count",
         [=](auto& b) { put_le32(b.data() + p.sector + 488, le32(b.data() + p.sector + 488) + 5); }},
        {"volume-dirty", [=](auto& b) { b[p.fat + 7] &= 0xF7; }},  // The clean shutdown bit of FAT entry 1.
        {"bitmap-lost",
         [=](auto& b) {
             // A free cluster near the end gets an end mark in both FATs: lost.
             for (usize copy = 0; copy < 2; ++copy) {
                 put_le32(b.data() + p.fat + copy * p.fat_bytes + 4 * (clusters + 2 - 10), 0x0FFFFFFF);
             }
         }},
    };
}

/// Damages a FAT32 volume in known ways; each must give its code.
TEST(FatCheck, FindsFat32Damage) {
    const auto good = made_volume(VolumeKind::fat32);
    for (const auto& damage : fat32_damage(good)) {
        auto b = good;
        damage.apply(b);
        const auto r = checked(b);
        EXPECT_GT(count_of(r, damage.code), 0U) << damage.code << "\n" << text_of(r);
        if (std::string_view(damage.code) == "bitmap-lost") {
            EXPECT_TRUE(r.clean()) << text_of(r);  // Lost clusters are a warning.
        }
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

/// Puts the set checksum of the entry set that starts at a File entry.
void reseal(std::vector<u8>& b, usize file) {
    const usize set_bytes = (1 + usize{b[file + 1]}) * 32;
    put_le16(b.data() + file + 2, detail::exfat_set_checksum(std::span<const u8>(b.data() + file, set_bytes)));
}

/// The damage kinds of an exFAT volume of made_volume(): the FindsExfatDamage and RepairsExfatDamage tests use them.
std::vector<Damage> exfat_damage(const std::vector<u8>& good) {
    const auto p = exfat_places(good);
    EXPECT_NE(p.bitmap, 0U);
    EXPECT_NE(p.upcase, 0U);
    return {
        {"boot-checksum", [=](auto& b) { b[100] ^= 0xFF; }},
        {"volume-dirty", [=](auto& b) { b[106] |= 0x02; }},  // The flags are not in the checksum.
        {"set-checksum", [=](auto& b) { b[find(b, utf16("README"), p.heap)] ^= 0x01; }},
        {"name-hash",
         [=](auto& b) {
             // A name hash that is wrong, with a set checksum that agrees.
             const usize name = find(b, utf16("README"), p.heap) - 2;
             b[name - 32 + 4] ^= 0x01;
             reseal(b, name - 64);
         }},
        {"name-duplicate",
         [=](auto& b) {
             // README.TXT becomes a second "empty.dat" (the same length), with a hash and a checksum that agree.
             const usize name = find(b, utf16("README.TXT"), p.heap);
             const std::string other = utf16("empty.dat!");
             std::memcpy(b.data() + name, other.data(), other.size());
             b[name - 2 - 32 + 3] = 9;  // The name length.
             const usize empty = find(b, utf16("empty.dat"), p.heap) - 2;
             std::memcpy(b.data() + name - 2 - 32 + 4, b.data() + empty - 32 + 4, 2);  // The same name hash.
             reseal(b, name - 2 - 64);
         }},
        {"bitmap-free-in-use", [=](auto& b) { b[p.bitmap] = 0; }},
        {"bitmap-lost", [=](auto& b) { b[p.bitmap + static_cast<usize>(48 * kMiB) / p.cluster / 8 - 8] = 0xFF; }},
        {"upcase-checksum", [=](auto& b) { b[p.upcase + 10] ^= 0x01; }},
        {"stream-sizes",
         [=](auto& b) {
             // A valid data length past the data length.
             const usize stream = find(b, utf16("big.bin"), p.heap) - 2 - 32;
             detail::put_le64(b.data() + stream + 8, le64(b.data() + stream + 24) + 1);
             reseal(b, stream - 32);
         }},
        {"cross-link",
         [=](auto& b) {
             // README.TXT starts at the first cluster of big.bin.
             const usize readme = find(b, utf16("README"), p.heap) - 2 - 32;
             const usize stream = find(b, utf16("big.bin"), p.heap) - 2 - 32;
             std::memcpy(b.data() + readme + 20, b.data() + stream + 20, 4);
             reseal(b, readme - 32);
         }},
        {"entry-orphan",
         [=](auto& b) {
             // A Stream Extension entry after the end of the root folder entries.
             usize at = p.root;
             while (b[at] != 0) {
                 at += 32;
             }
             b[at] = 0xC0;
             b[at + 32] = 0;
         }},
    };
}

/// Damages an exFAT volume in known ways; each must give its code.
TEST(FatCheck, FindsExfatDamage) {
    const auto good = made_volume(VolumeKind::exfat);
    for (const auto& damage : exfat_damage(good)) {
        auto b = good;
        damage.apply(b);
        const auto r = checked(b);
        EXPECT_GT(count_of(r, damage.code), 0U) << damage.code << "\n" << text_of(r);
        if (std::string_view(damage.code) == "boot-checksum") {
            EXPECT_GT(count_of(r, "boot-backup-differs"), 0U);
        } else if (std::string_view(damage.code) == "volume-dirty") {
            EXPECT_EQ(count_of(r, "boot-checksum"), 0U);
        } else if (std::string_view(damage.code) == "set-checksum") {
            EXPECT_GT(count_of(r, "name-hash"), 0U);
        } else if (std::string_view(damage.code) == "name-hash") {
            EXPECT_EQ(count_of(r, "set-checksum"), 0U);
        }
    }
}

/// Repairs the bytes of a volume on a memory drive, and puts the repaired bytes back.
RepairReport repaired(std::vector<u8>& bytes, bool dry_run = false) {
    MemoryDrive drive(bytes.size());
    std::copy(bytes.begin(), bytes.end(), drive.bytes().begin());
    RepairOptions options;
    options.dry_run = dry_run;
    auto report = repair_volume(drive, 0, drive.size(), options);
    EXPECT_TRUE(report.ok()) << report.error().message;
    bytes = drive.bytes();
    return report.ok() ? std::move(report).value() : RepairReport{};
}

/// Reads a file of a FAT or exFAT volume, or gives an empty vector.
std::vector<u8> file_of(const std::vector<u8>& bytes, std::string_view path) {
    MemorySource source(bytes, 512);
    const auto read_from = [&](Volume& volume) {
        auto entry = volume.find(path);
        std::vector<u8> out;
        if (entry.ok()) {
            out.resize(static_cast<usize>(entry.value().size));
            auto n = volume.read(entry.value(), 0, out);
            out.resize(n.ok() ? n.value() : 0);
        }
        return out;
    };
    if (has_exfat(source)) {
        auto volume = open_exfat(source);
        return volume.ok() ? read_from(volume.value()) : std::vector<u8>{};
    }
    auto volume = open_fat(source);
    return volume.ok() ? read_from(volume.value()) : std::vector<u8>{};
}

/// Repairs each damage kind and checks the result: the repair changes something, the volume is clean with no
/// warnings after it, a second repair changes nothing, and a file that the damage does not touch keeps its data.
void expect_repairs(const std::vector<u8>& good, const std::vector<Damage>& damages) {
    const auto kept = pattern(501, 1);
    const std::string kept_path = "/Many/File with a long name 1.bin";
    ASSERT_EQ(file_of(good, kept_path), kept);
    for (const auto& damage : damages) {
        auto b = good;
        damage.apply(b);
        const auto damaged = b;
        auto dry = b;
        const auto planned = repaired(dry, true);
        EXPECT_EQ(dry, damaged) << damage.code << ": a dry run wrote";
        EXPECT_FALSE(planned.actions.empty()) << damage.code;
        const auto report = repaired(b);
        EXPECT_GT(count_of(report.before, damage.code), 0U) << damage.code;
        EXPECT_FALSE(report.actions.empty()) << damage.code;
        EXPECT_TRUE(std::any_of(report.actions.begin(), report.actions.end(),
                                [&](const RepairAction& a) { return a.code == damage.code; }))
            << damage.code << "\n"
            << repair_report_text(report);
        EXPECT_TRUE(report.repaired()) << damage.code << "\n" << repair_report_text(report);
        const auto after = checked(b);
        EXPECT_TRUE(after.clean()) << damage.code << "\n" << text_of(after);
        EXPECT_EQ(after.count(FindingLevel::warning), 0U) << damage.code << "\n" << text_of(after);
        EXPECT_EQ(file_of(b, kept_path), kept) << damage.code;
        const auto again = repaired(b);
        EXPECT_TRUE(again.actions.empty()) << damage.code << "\n" << repair_report_text(again);
    }
}

/// The volumes of the writers need no repair: the repair writes nothing.
TEST(FatRepair, CleanVolumesStayTheSame) {
    for (auto bytes : {made_floppy(), made_volume(VolumeKind::fat32), made_volume(VolumeKind::exfat)}) {
        const auto before = bytes;
        const auto report = repaired(bytes);
        EXPECT_TRUE(report.actions.empty()) << repair_report_text(report);
        EXPECT_EQ(report.sectors_written, 0U);
        EXPECT_EQ(bytes, before);
    }
}

/// Each damage of a FAT32 volume is repaired.
TEST(FatRepair, RepairsFat32Damage) {
    const auto good = made_volume(VolumeKind::fat32);
    expect_repairs(good, fat32_damage(good));
}

/// Each damage of an exFAT volume is repaired.
TEST(FatRepair, RepairsExfatDamage) {
    const auto good = made_volume(VolumeKind::exfat);
    expect_repairs(good, exfat_damage(good));
}

/// A repair of a FAT12 floppy writes the 12-bit entries: a cut chain and a lost cluster.
TEST(FatRepair, RepairsFat12Damage) {
    auto b = made_floppy();
    const usize big = find(b, "BIG     BIN");
    const usize first = le16(b.data() + big + 26);
    const usize fat = 512;
    // The second cluster of big.bin is a link to cluster 1 (not valid) in both FATs.
    const usize second = first & 1U ? le16(b.data() + fat + first + first / 2) >> 4U
                                    : le16(b.data() + fat + first + first / 2) & 0x0FFFU;
    for (usize copy = 0; copy < 2; ++copy) {
        const usize at = fat + copy * 9 * 512 + second + second / 2;
        const u16 v = le16(b.data() + at);
        put_le16(b.data() + at, static_cast<u16>(second & 1U ? (v & 0x000FU) | (1U << 4U) : (v & 0xF000U) | 1U));
    }
    const auto report = repaired(b);
    EXPECT_GT(count_of(report.before, "chain-invalid"), 0U) << repair_report_text(report);
    EXPECT_TRUE(report.repaired()) << repair_report_text(report);
    const auto after = checked(b);
    EXPECT_TRUE(after.clean()) << text_of(after);
    EXPECT_EQ(after.count(FindingLevel::warning), 0U) << text_of(after);
    EXPECT_EQ(after.file_system, "FAT12");
}

/// Random bytes in the metadata must not stop the repair or make it write outside the volume. Most damaged volumes
/// become clean; the test counts them so that a change that repairs less shows in its output.
TEST(FatRepair, SurvivesDamagedVolumes) {
    std::mt19937 random(2028);
    u32 clean = 0;
    u32 total = 0;
    for (const auto& good : {made_volume(VolumeKind::fat32), made_volume(VolumeKind::exfat), made_floppy()}) {
        for (int round = 0; round < 12; ++round) {
            auto bytes = good;
            const usize area = std::min<usize>(bytes.size(), usize{2} << 20U);
            for (int i = 0; i < 40; ++i) {
                bytes[random() % area] = static_cast<u8>(random());
            }
            MemoryDrive drive(bytes.size());
            std::copy(bytes.begin(), bytes.end(), drive.bytes().begin());
            auto report = repair_volume(drive, 0, drive.size());
            if (report.ok()) {
                ++total;
                clean += report.value().repaired() ? 1U : 0U;
            }
            EXPECT_EQ(drive.size(), bytes.size());
        }
    }
    std::printf("%u of %u damaged volumes are clean after the repair\n", clean, total);
    EXPECT_GT(clean, total / 2);
}

/// The text of the warning names the loss of data, and the reports name the changes.
TEST(FatRepair, ReportsTheChanges) {
    EXPECT_NE(repair_warning_text().find("data loss"), std::string_view::npos);
    auto b = made_volume(VolumeKind::fat32);
    put_le32(b.data() + find(b, "BIG     BIN") + 28, 1);
    const auto report = repaired(b);
    EXPECT_NE(repair_report_text(report).find("chain-long"), std::string::npos);
    EXPECT_NE(repair_report_json(report).find("\"actions\":[{\"code\":\"chain-long\""), std::string::npos);
    MemorySource source(b, 512);
    EXPECT_TRUE(can_repair_volume(source));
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
