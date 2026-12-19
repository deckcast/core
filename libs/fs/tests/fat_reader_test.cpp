// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/recover.hpp>

#include "erase_plan_apply.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u32 seed) {
    std::vector<u8> out(size);
    u32 x = 0x9E3779B9U ^ seed;
    for (auto& b : out) {
        x = x * 1664525U + 1013904223U;
        b = static_cast<u8>(x >> 24U);
    }
    return out;
}

/// Writes a little-endian u16.
void put16(std::vector<u8>& b, usize at, u32 v) {
    b[at] = static_cast<u8>(v);
    b[at + 1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian u32.
void put32(std::vector<u8>& b, usize at, u32 v) {
    put16(b, at, v & 0xFFFFU);
    put16(b, at + 2, v >> 16U);
}

/// A 1.44 MB FAT12 floppy that the test writes by hand: 512-byte sectors, one sector for each cluster, two FATs of
/// 9 sectors, and 224 root records. Cluster N is at sector 33 + N - 2.
class Floppy {
public:
    /// Writes the boot sector and the media bytes of both FATs.
    Floppy() : bytes(1474560, 0) {
        const u8 jump[] = {0xEB, 0x3C, 0x90};
        std::memcpy(bytes.data(), jump, 3);
        std::memcpy(bytes.data() + 3, "MSDOS5.0", 8);
        put16(bytes, 11, 512);
        bytes[13] = 1;
        put16(bytes, 14, 1);
        bytes[16] = 2;
        put16(bytes, 17, 224);
        put16(bytes, 19, 2880);
        bytes[21] = 0xF0;
        put16(bytes, 22, 9);
        bytes[38] = 0x29;
        put32(bytes, 39, 0x1234ABCD);
        std::memcpy(bytes.data() + 43, "BOOT LABEL ", 11);
        std::memcpy(bytes.data() + 54, "FAT12   ", 8);
        bytes[510] = 0x55;
        bytes[511] = 0xAA;
        set_fat(0, 0xFF0);
        set_fat(1, 0xFFF);
    }

    /// Sets the 12-bit FAT entry of a cluster in both FATs.
    void set_fat(u32 cluster, u32 value) {
        for (u32 copy = 0; copy < 2; ++copy) {
            const usize at = 512 + copy * 9 * 512 + cluster * 3 / 2;
            u32 v = static_cast<u32>(bytes[at]) | (static_cast<u32>(bytes[at + 1]) << 8U);
            v = (cluster & 1U) != 0 ? (v & 0x000FU) | (value << 4U) : (v & 0xF000U) | value;
            put16(bytes, at, v);
        }
    }

    /// Gives the byte offset of a cluster.
    static usize cluster_at(u32 cluster) { return (33 + cluster - 2) * 512; }
    /// Gives cluster_at() as an iterator offset.
    static std::ptrdiff_t cluster_step(u32 cluster) { return static_cast<std::ptrdiff_t>(cluster_at(cluster)); }

    /// Writes a short record at a byte offset.
    void record(usize at, const char (&name)[12], u8 attr, u32 cluster, u32 size, u8 nt = 0) {
        std::memcpy(bytes.data() + at, name, 11);
        bytes[at + 11] = attr;
        bytes[at + 12] = nt;
        put16(bytes, at + 22, (14U << 11U) | (30U << 5U) | 5U);  // 14:30:10
        put16(bytes, at + 24, (46U << 9U) | (12U << 5U) | 14U);  // 2026-12-14
        put16(bytes, at + 26, cluster);
        put32(bytes, at + 28, size);
    }

    /// Writes the long name records of a name before a short record at at; gives the offset of the short record.
    usize long_name(usize at, const std::u16string& name, const char (&short_name)[12]) {
        u8 sum = 0;
        for (int i = 0; i < 11; ++i) {
            sum = static_cast<u8>(((sum & 1U) != 0 ? 0x80U : 0U) + (sum >> 1U) + static_cast<u8>(short_name[i]));
        }
        const usize count = (name.size() + 12) / 13;
        static constexpr u8 kAt[] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        for (usize k = 0; k < count; ++k) {
            const usize ordinal = count - k;
            const usize r = at + k * 32;
            bytes[r] = static_cast<u8>(ordinal | (k == 0 ? 0x40U : 0U));
            bytes[r + 11] = 0x0F;
            bytes[r + 13] = sum;
            for (usize c = 0; c < 13; ++c) {
                const usize i = (ordinal - 1) * 13 + c;
                const u32 v = i < name.size() ? name[i] : i == name.size() ? 0U : 0xFFFFU;
                put16(bytes, r + kAt[c], v);
            }
        }
        return at + count * 32;
    }

    std::vector<u8> bytes;
};

/// The data of the files of the floppy.
const std::vector<u8> kReadme = pattern(100, 1);
const std::vector<u8> kLong = pattern(1300, 2);

/// Makes the floppy: a label record, README.TXT (lowercase flags), a long name file of 3 clusters out of order, a
/// deleted record, and the folder DOCS with "Notes ä.txt".
Floppy make_floppy() {
    Floppy f;
    const usize root = 19 * 512;
    f.record(root, "FLOPPY 2026", 0x08, 0, 0);
    f.record(root + 32, "README  TXT", 0x20, 2, static_cast<u32>(kReadme.size()), 0x18);
    std::copy(kReadme.begin(), kReadme.end(), f.bytes.begin() + Floppy::cluster_step(2));
    f.set_fat(2, 0xFFF);
    usize at = f.long_name(root + 64, u"A long file name.data", "ALONGF~1DAT");
    f.record(at, "ALONGF~1DAT", 0x20, 5, static_cast<u32>(kLong.size()));
    // The chain 5 -> 3 -> 7: odd and even FAT12 entries.
    f.set_fat(5, 3);
    f.set_fat(3, 7);
    f.set_fat(7, 0xFFF);
    std::copy(kLong.begin(), kLong.begin() + 512, f.bytes.begin() + Floppy::cluster_step(5));
    std::copy(kLong.begin() + 512, kLong.begin() + 1024, f.bytes.begin() + Floppy::cluster_step(3));
    std::copy(kLong.begin() + 1024, kLong.end(), f.bytes.begin() + Floppy::cluster_step(7));
    f.record(at + 32, "GONE    TXT", 0x20, 9, 10);
    f.bytes[at + 32] = 0xE5;
    f.record(at + 64, "DOCS       ", 0x10 | 0x02, 4, 0);
    f.set_fat(4, 0xFFF);
    const usize docs = Floppy::cluster_at(4);
    f.record(docs, ".          ", 0x10, 4, 0);
    f.record(docs + 32, "..         ", 0x10, 0, 0);
    at = f.long_name(docs + 64, u"Notes ä.txt", "NOTES~1 TXT");
    f.record(at, "NOTES~1 TXT", 0x20, 0, 0);
    return f;
}

/// Reads all of a file.
std::vector<u8> read_all(FatVolume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto n = v.read(e, 0, out);
    EXPECT_TRUE(n.ok()) << (n.ok() ? "" : n.error().message);
    return out;
}

/// The hand-made FAT12 floppy: the label of the root folder, short and long names, a chain out of order, a hidden
/// folder and a deleted record.
TEST(FatReader, ReadsAFat12Floppy) {
    MemorySource source(make_floppy().bytes, 512);
    EXPECT_TRUE(has_fat(source));
    auto opened = open_fat(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& v = opened.value();
    EXPECT_EQ(v.info().type, FatType::fat12);
    EXPECT_EQ(v.info().label, "FLOPPY 2026");
    EXPECT_EQ(v.info().serial, 0x1234ABCDU);
    EXPECT_EQ(v.info().cluster_bytes, 512U);
    EXPECT_EQ(v.info().clusters, 2847U);
    EXPECT_STREQ(to_string(v.info().type), "FAT12");

    auto root = v.list(v.root());
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 3U);
    EXPECT_EQ(root.value()[0].name, "DOCS");
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_TRUE(root.value()[0].hidden);
    EXPECT_EQ(root.value()[1].name, "readme.txt");
    EXPECT_EQ(root.value()[1].modified.year, 2026);
    EXPECT_EQ(root.value()[1].modified.month, 12);
    EXPECT_EQ(root.value()[1].modified.second, 10);
    EXPECT_EQ(root.value()[2].name, "A long file name.data");
    EXPECT_EQ(read_all(v, root.value()[1]), kReadme);
    EXPECT_EQ(read_all(v, root.value()[2]), kLong);

    // A read in the middle, and a read after the end.
    std::vector<u8> part(600);
    auto n = v.read(root.value()[2], 700, part);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), 600U);
    EXPECT_TRUE(std::equal(part.begin(), part.end(), kLong.begin() + 700));
    EXPECT_EQ(v.read(root.value()[2], 5000, part).value(), 0U);

    auto ranges = v.extents(root.value()[2]);
    ASSERT_TRUE(ranges.ok());
    ASSERT_EQ(ranges.value().size(), 3U);
    EXPECT_EQ(ranges.value()[0].block, Floppy::cluster_at(5));
    EXPECT_EQ(ranges.value()[2].length, 1300U - 1024U);

    auto found = v.find("/docs/NOTES \xc3\xa4.TXT");
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().name, "Notes \xc3\xa4.txt");
    EXPECT_EQ(found.value().size, 0U);
    EXPECT_FALSE(v.find("/GONE.TXT").ok());

    std::vector<std::string> paths;
    ASSERT_TRUE(v.walk([&](const std::string& p, const Entry&) {
                     paths.push_back(p);
                     return true;
                 }).ok());
    EXPECT_EQ(paths,
              (std::vector<std::string>{"/DOCS", "/DOCS/Notes \xc3\xa4.txt", "/readme.txt", "/A long file name.data"}));
}

/// Writes E5h over the first byte of count records from a byte offset, as a delete does.
void mark_deleted(Floppy& f, usize at, usize count) {
    for (usize i = 0; i < count; ++i) {
        f.bytes[at + i * 32] = 0xE5;
    }
}

/// The deleted files of the floppy: a long name and its first letter come back, the first letter of a short name
/// becomes "_", a file skips a used cluster, a deleted folder gives its records, and files whose data is gone, empty
/// or written over are not in the list.
TEST(FatReader, FindsDeletedFiles) {
    Floppy f = make_floppy();
    const usize root = 19 * 512;
    // GONE.TXT (cluster 9, 10 bytes) of make_floppy() now has data.
    const auto gone = pattern(10, 9);
    std::copy(gone.begin(), gone.end(), f.bytes.begin() + Floppy::cluster_step(9));
    // "Holiday photo.jpg": 700 bytes in the free clusters 10 and 11, with a JPEG header.
    auto photo = pattern(700, 10);
    photo[0] = 0xFF;
    photo[1] = 0xD8;
    photo[2] = 0xFF;
    std::copy(photo.begin(), photo.end(), f.bytes.begin() + Floppy::cluster_step(10));
    usize at = f.long_name(root + 224, u"Holiday photo.jpg", "HOLIDA~1JPG");
    f.record(at, "HOLIDA~1JPG", 0x20, 10, 700);
    mark_deleted(f, root + 224, 3);
    // SPLIT.BIN: 1500 bytes from cluster 12; the live LIVE.BIN uses cluster 13, so the data goes on in 14 and 15.
    const auto split = pattern(1500, 12);
    std::copy(split.begin(), split.begin() + 512, f.bytes.begin() + Floppy::cluster_step(12));
    std::copy(split.begin() + 512, split.end(), f.bytes.begin() + Floppy::cluster_step(14));
    f.record(root + 320, "SPLIT   BIN", 0x20, 12, 1500);
    mark_deleted(f, root + 320, 1);
    f.record(root + 352, "LIVE    BIN", 0x20, 13, 5);
    f.set_fat(13, 0xFFF);
    std::fill_n(f.bytes.begin() + Floppy::cluster_step(13), 5, u8{0x41});
    // OVER.TXT starts in cluster 2, which README.TXT uses now.
    f.record(root + 384, "OVER    TXT", 0x20, 2, 50);
    mark_deleted(f, root + 384, 1);
    // FAKE.PNG has no PNG header.
    const auto fake = pattern(300, 16);
    std::copy(fake.begin(), fake.end(), f.bytes.begin() + Floppy::cluster_step(16));
    f.record(root + 416, "FAKE    PNG", 0x20, 16, 300);
    mark_deleted(f, root + 416, 1);
    // The deleted folder OLD (cluster 20) with INSIDE.BIN (cluster 21), whose record the delete did not change.
    f.record(root + 448, "OLD        ", 0x10, 20, 0);
    mark_deleted(f, root + 448, 1);
    const usize old = Floppy::cluster_at(20);
    f.record(old, ".          ", 0x10, 20, 0);
    f.record(old + 32, "..         ", 0x10, 0, 0);
    f.record(old + 64, "INSIDE  BIN", 0x20, 21, 400);
    const auto inside = pattern(400, 21);
    std::copy(inside.begin(), inside.end(), f.bytes.begin() + Floppy::cluster_step(21));
    // EMPTY.TXT has no data.
    f.record(root + 480, "EMPTY   TXT", 0x20, 0, 0);
    mark_deleted(f, root + 480, 1);

    MemorySource source(f.bytes, 512);
    auto opened = open_fat(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto found = opened.value().deleted();
    ASSERT_TRUE(found.ok()) << found.error().message;
    const auto& items = found.value();
    std::vector<std::string> paths;
    for (const auto& item : items) {
        paths.push_back(item.path);
        EXPECT_EQ(item.kind, RecoveredKind::deleted);
    }
    ASSERT_EQ(paths, (std::vector<std::string>{"/Holiday photo.jpg", "/_AKE.PNG", "/_LD", "/_LD/INSIDE.BIN",
                                               "/_ONE.TXT", "/_PLIT.BIN"}));

    /// Reads all of a recovered file.
    const auto read_item = [&](const RecoveredFile& item) {
        std::vector<u8> out(static_cast<usize>(item.entry.size));
        auto n = read_recovered(source, item, 0, out);
        EXPECT_TRUE(n.ok() && n.value() == out.size());
        return out;
    };
    EXPECT_EQ(items[0].confidence, Confidence::high);
    EXPECT_FALSE(items[0].name_guessed);
    EXPECT_EQ(items[0].entry.modified.year, 2026);
    EXPECT_EQ(read_item(items[0]), photo);
    EXPECT_EQ(items[1].confidence, Confidence::low);
    EXPECT_TRUE(items[1].name_guessed);
    EXPECT_EQ(read_item(items[1]), fake);
    EXPECT_TRUE(items[2].entry.folder);
    EXPECT_EQ(items[2].confidence, Confidence::medium);
    EXPECT_EQ(items[3].confidence, Confidence::high);
    EXPECT_EQ(read_item(items[3]), inside);
    EXPECT_EQ(read_item(items[4]), gone);
    EXPECT_EQ(items[5].confidence, Confidence::medium);
    ASSERT_EQ(items[5].entry.extents.size(), 2U);
    EXPECT_EQ(items[5].entry.extents[1].block, Floppy::cluster_at(14));
    EXPECT_EQ(read_item(items[5]), split);
    std::vector<u8> part(100);
    auto n = read_recovered(source, items[5], 480, part);
    ASSERT_TRUE(n.ok());
    EXPECT_TRUE(std::equal(part.begin(), part.end(), split.begin() + 480));
    EXPECT_STREQ(to_string(items[5].confidence), "medium");
    EXPECT_STREQ(to_string(items[5].kind), "deleted");

    // The live files are the same as before.
    auto live = opened.value().list(opened.value().root());
    ASSERT_TRUE(live.ok());
    EXPECT_EQ(live.value().size(), 4U);
}

/// The headers of known extensions, and extensions without a known header.
TEST(FatReader, ChecksHeadersOfExtensions) {
    const std::vector<u8> jpeg{0xFF, 0xD8, 0xFF, 0xE0};
    const std::vector<u8> mp4{0, 0, 0, 0x20, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm'};
    const std::vector<u8> sync{0xFF, 0xFB, 0x90, 0x00};
    EXPECT_EQ(header_matches("a.JPG", jpeg), true);
    EXPECT_EQ(header_matches("a.png", jpeg), false);
    EXPECT_EQ(header_matches("clip.m4a", mp4), true);
    EXPECT_EQ(header_matches("song.mp3", sync), true);
    EXPECT_EQ(header_matches("notes.txt", jpeg), std::nullopt);
    EXPECT_EQ(header_matches("noext", jpeg), std::nullopt);
    EXPECT_EQ(header_matches("short.pdf", std::vector<u8>{'%'}), false);
}

/// A FAT32 volume of write_fat32(): folders, long names, and files of many clusters.
TEST(FatReader, ReadsAFat32VolumeOfTheWriter) {
    MemoryDrive drive(80U << 20U);
    std::map<std::string, std::vector<u8>> files{
        {"EFI/BOOT/BOOTX64.EFI", pattern(300000, 3)},
        {"sources/A file with a long name.bin", pattern(70000, 4)},
        {"README.TXT", pattern(12, 5)},
        {"empty.txt", {}},
    };
    std::vector<FatNode> nodes;
    for (const auto& [path, data] : files) {
        FatNode n;
        n.path = path;
        n.size = data.size();
        const auto* d = &data;
        n.read = [d](u64 offset, std::span<u8> out) {
            std::copy_n(d->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return Result<void>{};
        };
        nodes.push_back(std::move(n));
    }
    Fat32Options options;
    options.label = "DUB TEST";
    options.volume_id = 0xCAFEF00D;
    ASSERT_TRUE(write_fat32(drive, 0, drive.size(), nodes, options).ok());
    MemorySource source(drive.bytes(), 512);
    auto opened = open_fat(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& v = opened.value();
    EXPECT_EQ(v.info().type, FatType::fat32);
    EXPECT_EQ(v.info().label, "DUB TEST");
    EXPECT_EQ(v.info().serial, 0xCAFEF00DU);
    std::map<std::string, std::vector<u8>> seen;
    ASSERT_TRUE(v.walk([&](const std::string& p, const Entry& e) {
                     if (!e.folder) {
                         seen[p.substr(1)] = read_all(v, e);
                     }
                     return true;
                 }).ok());
    EXPECT_EQ(seen, files);
    auto efi = v.find("/efi/boot/bootx64.efi");
    ASSERT_TRUE(efi.ok());
    EXPECT_EQ(efi.value().size, 300000U);
}

/// Sources that are not FAT: zeros, an NTFS boot sector, an exFAT boot sector.
TEST(FatReader, RefusesOtherVolumes) {
    MemorySource zeros(std::vector<u8>(4096, 0), 512);
    EXPECT_FALSE(has_fat(zeros));
    EXPECT_EQ(open_fat(zeros).error().code, ErrorCode::parse);
    auto floppy = make_floppy().bytes;
    std::memcpy(floppy.data() + 3, "EXFAT   ", 8);
    MemorySource exfat(floppy, 512);
    EXPECT_EQ(open_fat(exfat).error().code, ErrorCode::unsupported);
    std::memcpy(floppy.data() + 3, "NTFS    ", 8);
    MemorySource ntfs(floppy, 512);
    EXPECT_EQ(open_fat(ntfs).error().code, ErrorCode::parse);
    MemorySource tiny(std::vector<u8>(100, 0), 100);
    EXPECT_FALSE(open_fat(tiny).ok());
}

/// Loops in the chains and in the folders end, and a short chain gives parse.
TEST(FatReader, StopsAtLoops) {
    auto f = make_floppy();
    f.set_fat(7, 5);  // The long name file: 5 -> 3 -> 7 -> 5 ...
    // DOCS gets a record of a folder that is the root's DOCS again.
    f.record(Floppy::cluster_at(4) + 96, "AGAIN      ", 0x10, 4, 0);
    MemorySource source(f.bytes, 512);
    auto opened = open_fat(source);
    ASSERT_TRUE(opened.ok());
    auto& v = opened.value();
    auto file = v.find("/A long file name.data");
    ASSERT_TRUE(file.ok());
    // The size is three clusters, so the loop is not seen by a read of the size.
    EXPECT_EQ(read_all(v, file.value()), kLong);
    usize count = 0;
    ASSERT_TRUE(v.walk([&](const std::string&, const Entry&) { return ++count < 1000; }).ok());
    EXPECT_LT(count, 20U);

    f.set_fat(3, 0xFFF);  // Now the chain is 5 -> 3: shorter than the file.
    MemorySource cut(f.bytes, 512);
    auto v2 = open_fat(cut);
    ASSERT_TRUE(v2.ok());
    std::vector<u8> out(1300);
    EXPECT_EQ(v2.value().read(file.value(), 0, out).error().code, ErrorCode::parse);
}

/// Random damage in the boot sector, the FATs and the folders does not crash the reader or the deleted-file scan, or
/// make them loop.
TEST(FatReader, SurvivesDamagedVolumes) {
    u32 x = 99;
    for (int round = 0; round < 300; ++round) {
        auto f = make_floppy();
        for (int k = 0; k < 40; ++k) {
            x = x * 1664525U + 1013904223U;
            const usize regions[] = {0, 512, 19 * 512, Floppy::cluster_at(4)};
            const usize at = regions[(x >> 4U) % 4] + (x >> 12U) % 512;
            f.bytes[at] = static_cast<u8>(x >> 24U);
        }
        MemorySource source(std::move(f.bytes), 512);
        auto opened = open_fat(source);
        if (!opened.ok()) {
            continue;
        }
        auto& v = opened.value();
        std::vector<u8> buffer(4096);
        (void)v.walk([&](const std::string&, const Entry& e) {
            if (!e.folder) {
                for (u64 at = 0; at < std::min<u64>(e.size, 1U << 20U); at += buffer.size()) {
                    auto n = v.read(e, at, buffer);
                    if (!n.ok() || n.value() == 0) {
                        break;
                    }
                }
            }
            return true;
        });
        auto lost = v.deleted();
        if (lost.ok()) {
            for (const auto& item : lost.value()) {
                if (!item.entry.folder) {
                    (void)read_recovered(source, item, 0, buffer);
                }
            }
        }
    }
}

/// Gives the 12-bit entry of a cluster in a FAT copy of the floppy.
u32 fat12_entry(const std::vector<u8>& bytes, u32 copy, u32 cluster) {
    const usize at = 512 + copy * 9 * 512 + cluster * 3 / 2;
    const u32 v = static_cast<u32>(bytes[at]) | (static_cast<u32>(bytes[at + 1]) << 8U);
    return (cluster & 1U) != 0 ? v >> 4U : v & 0x0FFFU;
}

/// The erase plan of a file with a chain out of order and of a folder: the clusters are written over, the records
/// are marked deleted without their names, the FAT entries are 0 in both FATs, and the neighbour entries stay.
TEST(FatReader, PlansASecureErase) {
    Floppy f = make_floppy();
    std::vector<u8> bytes = f.bytes;
    {
        MemorySource source(bytes, 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        EXPECT_EQ(v.value().erase_plan("/").error().code, ErrorCode::invalid_argument);
        EXPECT_EQ(v.value().erase_plan("/nothing.txt").error().code, ErrorCode::not_found);
        auto plan = v.value().erase_plan("/a long FILE name.data");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().files, 1U);
        EXPECT_EQ(plan.value().bytes, kLong.size());
        // Clusters 3 and 5 are apart from cluster 7; the slack of cluster 7 is in the plan.
        ASSERT_EQ(plan.value().data.size(), 3U);
        EXPECT_EQ(plan.value().data[0].block, Floppy::cluster_at(3));
        EXPECT_EQ(plan.value().data[2].length, 512U);
        test::apply_plan(bytes, plan.value(), 0xA5);
    }
    {
        MemorySource source(bytes, 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        auto plan = v.value().erase_plan("/DOCS");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().folders, 1U);
        EXPECT_EQ(plan.value().files, 1U);
        test::apply_plan(bytes, plan.value(), 0x00);
    }
    for (u32 copy = 0; copy < 2; ++copy) {
        for (const u32 c : {3U, 4U, 5U, 7U}) {
            EXPECT_EQ(fat12_entry(bytes, copy, c), 0U) << "cluster " << c;
        }
        EXPECT_EQ(fat12_entry(bytes, copy, 2), 0xFFFU);
    }
    EXPECT_TRUE(std::all_of(bytes.begin() + Floppy::cluster_step(5), bytes.begin() + Floppy::cluster_step(6),
                            [](u8 b) { return b == 0xA5; }));
    MemorySource source(bytes, 512);
    auto v = open_fat(source);
    ASSERT_TRUE(v.ok());
    auto root = v.value().list(v.value().root());
    ASSERT_TRUE(root.ok());
    ASSERT_EQ(root.value().size(), 1U);
    EXPECT_EQ(read_all(v.value(), root.value()[0]), kReadme);
    // The names are gone: the deleted-file scan finds no long name and no folder of them.
    auto gone = v.value().deleted();
    ASSERT_TRUE(gone.ok());
    for (const auto& item : gone.value()) {
        EXPECT_EQ(item.path.find("long"), std::string::npos) << item.path;
        EXPECT_EQ(item.path.find("DOCS"), std::string::npos) << item.path;
    }
    auto space = v.value().free_space();
    ASSERT_TRUE(space.ok());
    EXPECT_EQ(space.value().front().block, Floppy::cluster_at(3));
}

/// One plan for two files whose FAT entries share bytes (clusters 2 and 3): both entries become 0.
TEST(FatReader, PlansAnEraseOfFilesThatShareAFatSector) {
    std::vector<u8> bytes = make_floppy().bytes;
    {
        MemorySource source(bytes, 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        EXPECT_EQ(v.value().erase_plan(std::vector<std::string>{}).error().code, ErrorCode::invalid_argument);
        auto plan = v.value().erase_plan(std::vector<std::string>{"/readme.txt", "/A long file name.data"});
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().files, 2U);
        // Clusters 2 and 3 join into one range.
        EXPECT_EQ(plan.value().data.front().block, Floppy::cluster_at(2));
        EXPECT_EQ(plan.value().data.front().length, 1024U);
        test::apply_plan(bytes, plan.value(), 0);
    }
    for (const u32 c : {2U, 3U, 5U, 7U}) {
        EXPECT_EQ(fat12_entry(bytes, 0, c), 0U) << "cluster " << c;
        EXPECT_EQ(fat12_entry(bytes, 1, c), 0U) << "cluster " << c;
    }
    EXPECT_EQ(fat12_entry(bytes, 0, 4), 0xFFFU);
}

}  // namespace
}  // namespace dc::fs
