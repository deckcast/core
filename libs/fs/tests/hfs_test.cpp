// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/hfs.hpp>

#include <gtest/gtest.h>

#include "hfs_image.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Writes a big-endian 16-bit value.
void put16(std::vector<u8>& b, usize at, u32 v) {
    b[at] = static_cast<u8>(v >> 8);
    b[at + 1] = static_cast<u8>(v);
}

/// Writes a big-endian 32-bit value.
void put32(std::vector<u8>& b, usize at, u32 v) {
    put16(b, at, v >> 16);
    put16(b, at + 2, v & 0xFFFF);
}

/// The allocation block size and the first allocation block (in 512-byte sectors) of the test volume.
constexpr u32 kBlock = 512;
constexpr u32 kFirstSector = 4;

/// Gives the byte offset of an allocation block of the test volume.
usize block_at(u32 block) {
    return usize{kFirstSector} * 512 + usize{block} * kBlock;
}

/// Writes a B-tree header node at an allocation block: the first leaf, the record count and the node count.
void header_node(std::vector<u8>& img, u32 block, u32 first_leaf, u32 records, u32 nodes) {
    const usize n = block_at(block);
    img[n + 8] = 1;  // A header node.
    put16(img, n + 10, 3);
    const usize h = n + 14;
    put16(img, h, first_leaf == 0 ? 0 : 1);
    put32(img, h + 2, first_leaf);
    put32(img, h + 6, records);
    put32(img, h + 10, first_leaf);
    put32(img, h + 14, first_leaf);
    put16(img, h + 18, 512);
    put16(img, h + 20, 37);
    put32(img, h + 22, nodes);
}

/// Writes a leaf node at an allocation block with the records, and the offsets at its end.
void leaf_node(std::vector<u8>& img, u32 block, const std::vector<std::vector<u8>>& records) {
    const usize n = block_at(block);
    img[n + 8] = 0xFF;
    img[n + 9] = 1;
    put16(img, n + 10, static_cast<u32>(records.size()));
    usize at = 14;
    for (usize i = 0; i < records.size(); ++i) {
        put16(img, n + 512 - 2 * (i + 1), static_cast<u32>(at));
        std::copy(records[i].begin(), records[i].end(), img.begin() + static_cast<std::ptrdiff_t>(n + at));
        at += records[i].size();
    }
    put16(img, n + 512 - 2 * (records.size() + 1), static_cast<u32>(at));
}

/// Makes a catalog key with the parent and the Mac Roman name, padded to an even length.
std::vector<u8> catalog_key(u32 parent, const std::string& name) {
    std::vector<u8> k(7 + name.size(), 0);
    k[0] = static_cast<u8>(6 + name.size());
    put32(k, 2, parent);
    k[6] = static_cast<u8>(name.size());
    std::copy(name.begin(), name.end(), k.begin() + 7);
    if (k.size() % 2 != 0) {
        k.push_back(0);
    }
    return k;
}

/// Makes a folder record.
std::vector<u8> folder_record(u32 parent, const std::string& name, u32 id) {
    auto r = catalog_key(parent, name);
    std::vector<u8> d(70, 0);
    d[0] = 1;
    put32(d, 6, id);
    put32(d, 14, 3'850'000'000U);  // 2025-12-31 (seconds since 1904).
    r.insert(r.end(), d.begin(), d.end());
    return r;
}

/// Makes a file record with the data fork and resource fork extents (start, count of up to three runs).
std::vector<u8> file_record(u32 parent, const std::string& name, u32 id, u32 size,
                            std::vector<std::pair<u16, u16>> data, u32 rsrc_size, std::vector<std::pair<u16, u16>> rsrc,
                            bool hidden = false) {
    auto r = catalog_key(parent, name);
    std::vector<u8> d(102, 0);
    d[0] = 2;
    std::copy_n("TEXTttxt", 8, d.begin() + 4);
    put16(d, 12, hidden ? 0x4000 : 0);
    put32(d, 20, id);
    put32(d, 26, size);
    put32(d, 36, rsrc_size);
    put32(d, 48, 3'850'000'000U);
    for (usize i = 0; i < data.size(); ++i) {
        put16(d, 74 + 4 * i, data[i].first);
        put16(d, 76 + 4 * i, data[i].second);
    }
    for (usize i = 0; i < rsrc.size(); ++i) {
        put16(d, 86 + 4 * i, rsrc[i].first);
        put16(d, 88 + 4 * i, rsrc[i].second);
    }
    r.insert(r.end(), d.begin(), d.end());
    return r;
}

/// Gives size bytes of a pattern.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 13 + seed);
    }
    return out;
}

/// The test volume: a root folder with a folder, a file with both forks, a file with an overflow extent, and a
/// hidden file whose name has a "/".
struct TestVolume {
    std::vector<u8> image = std::vector<u8>(800 * 1024, 0);
    std::vector<u8> readme = pattern(700, 1);
    std::vector<u8> rsrc = pattern(20, 2);
    std::vector<u8> big = pattern(2000, 3);
    std::vector<u8> note = pattern(5, 4);

    /// Builds the volume.
    TestVolume() {
        auto& img = image;
        const usize m = 1024;
        put16(img, m, 0x4244);
        put32(img, m + 2, 3'800'000'000U);
        put32(img, m + 6, 3'850'000'000U);
        put16(img, m + 18, 1500);
        put32(img, m + 20, kBlock);
        put16(img, m + 28, kFirstSector);
        const std::string label = "Test Vol \x8A";  // "ä" in Mac Roman.
        img[m + 36] = static_cast<u8>(label.size());
        std::copy(label.begin(), label.end(), img.begin() + m + 37);
        put32(img, m + 84, 3);
        put32(img, m + 88, 1);
        // The extents file: blocks 0 and 1 (a header node and a leaf node).
        put32(img, m + 130, 1024);
        put16(img, m + 134, 0);
        put16(img, m + 136, 2);
        // The catalog: blocks 2 to 4 (a header node and two leaf nodes).
        put32(img, m + 146, 1536);
        put16(img, m + 150, 2);
        put16(img, m + 152, 3);

        header_node(img, 0, 1, 1, 2);
        std::vector<u8> overflow(8 + 12, 0);
        overflow[0] = 7;
        overflow[1] = 0;  // The data fork.
        put32(overflow, 2, 18);
        put16(overflow, 6, 3);  // The fourth allocation block of the fork.
        put16(overflow, 8, 26);
        put16(overflow, 10, 1);
        leaf_node(img, 1, {overflow});

        header_node(img, 2, 1, 5, 3);
        leaf_node(img, 3,
                  {folder_record(1, label, 2), file_record(2, "Big", 18, 2000, {{20, 1}, {22, 1}, {24, 1}}, 0, {}),
                   folder_record(2, "Docs", 16)});
        put32(img, block_at(3), 2);  // The next leaf node.
        leaf_node(img, 4,
                  {file_record(2, "ReadMe", 17, 700, {{10, 2}}, 20, {{12, 1}}),
                   file_record(16, "Note/1", 19, 5, {{30, 1}}, 0, {}, true)});

        std::copy(readme.begin(), readme.end(), img.begin() + static_cast<std::ptrdiff_t>(block_at(10)));
        std::copy(rsrc.begin(), rsrc.end(), img.begin() + static_cast<std::ptrdiff_t>(block_at(12)));
        for (u32 i = 0; i < 4; ++i) {
            const u32 at = i < 3 ? 20 + 2 * i : 26;
            const usize n = std::min<usize>(512, big.size() - i * 512);
            std::copy_n(big.begin() + static_cast<std::ptrdiff_t>(i * 512), n,
                        img.begin() + static_cast<std::ptrdiff_t>(block_at(at)));
        }
        std::copy(note.begin(), note.end(), img.begin() + static_cast<std::ptrdiff_t>(block_at(30)));
    }
};

/// Reads a whole file.
std::vector<u8> read_all(HfsVolume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto n = v.read(e, 0, out);
    EXPECT_TRUE(n.ok());
    return out;
}

/// Opens the volume, lists the folders and reads both forks, also through the extents overflow file.
TEST(Hfs, ReadsFoldersAndForks) {
    TestVolume t;
    for (const u32 block_size : {512U, 2048U}) {
        std::vector<u8> bytes = t.image;
        MemorySource source(bytes, block_size);
        ASSERT_TRUE(has_hfs(source));
        auto volume = open_hfs(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        auto& v = volume.value();
        EXPECT_EQ(v.info().label, "Test Vol \xC3\xA4");
        EXPECT_EQ(v.info().block_size, kBlock);
        EXPECT_EQ(v.info().files, 3U);
        EXPECT_EQ(v.info().modified.year, 2025);
        EXPECT_EQ(v.root().name, v.info().label);

        auto root = v.list(v.root());
        ASSERT_TRUE(root.ok()) << root.error().message;
        ASSERT_EQ(root.value().size(), 3U);
        EXPECT_EQ(root.value()[0].name, "Docs");  // Folders first.
        EXPECT_TRUE(root.value()[0].folder);
        EXPECT_EQ(root.value()[0].modified.year, 2025);

        auto readme = v.find("/ReadMe");
        ASSERT_TRUE(readme.ok()) << readme.error().message;
        EXPECT_EQ(read_all(v, readme.value()), t.readme);
        std::vector<u8> part(100);
        auto n = v.read(readme.value(), 650, part);
        ASSERT_TRUE(n.ok());
        EXPECT_EQ(n.value(), 50U);
        EXPECT_TRUE(std::equal(part.begin(), part.begin() + 50, t.readme.begin() + 650));
        auto info = v.file_info(readme.value());
        ASSERT_TRUE(info.ok());
        EXPECT_EQ(info.value().type, "TEXT");
        EXPECT_EQ(info.value().creator, "ttxt");
        EXPECT_EQ(info.value().resource_size, 20U);
        std::vector<u8> fork(20);
        ASSERT_TRUE(v.read_resource(readme.value(), 0, fork).ok());
        EXPECT_EQ(fork, t.rsrc);

        auto big = v.find("/Big");
        ASSERT_TRUE(big.ok());
        EXPECT_EQ(read_all(v, big.value()), t.big);

        auto note = v.find("/Docs/Note:1");
        ASSERT_TRUE(note.ok()) << note.error().message;
        EXPECT_TRUE(note.value().hidden);
        EXPECT_EQ(read_all(v, note.value()), t.note);

        std::vector<std::string> paths;
        ASSERT_TRUE(v.walk([&paths](const std::string& path, const Entry&) {
                         paths.push_back(path);
                         return true;
                     }).ok());
        EXPECT_EQ(paths, (std::vector<std::string>{"/Docs", "/Docs/Note:1", "/Big", "/ReadMe"}));
        EXPECT_EQ(v.find("/Nope").error().code, ErrorCode::not_found);
    }
}

/// Finds the volume in an Apple partition map, as on a hybrid CD.
TEST(Hfs, ReadsAnApplePartitionMap) {
    TestVolume t;
    std::vector<u8> disk(64 * 1024 + t.image.size(), 0);
    put16(disk, 0, 0x4552);
    put16(disk, 2, 512);
    put16(disk, 512, 0x504D);
    put32(disk, 512 + 4, 1);
    put32(disk, 512 + 8, 128);  // 64 KiB.
    put32(disk, 512 + 12, static_cast<u32>(t.image.size() / 512));
    const std::string type = "Apple_HFS";
    std::copy(type.begin(), type.end(), disk.begin() + 512 + 48);
    std::copy(t.image.begin(), t.image.end(), disk.begin() + 64 * 1024);
    MemorySource source(disk, 2048);
    auto volume = open_hfs(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value().info().offset, 64U * 1024);
    auto readme = volume.value().find("/ReadMe");
    ASSERT_TRUE(readme.ok());
    EXPECT_EQ(read_all(volume.value(), readme.value()), t.readme);
}

/// Refuses a source without HFS, an HFS+ wrapper, and a damaged catalog.
TEST(Hfs, Refusals) {
    std::vector<u8> zeros(64 * 1024, 0);
    MemorySource empty(zeros, 2048);
    EXPECT_FALSE(has_hfs(empty));
    EXPECT_EQ(open_hfs(empty).error().code, ErrorCode::parse);

    TestVolume wrapped;
    put16(wrapped.image, 1024 + 124, 0x482B);
    MemorySource w(wrapped.image, 512);
    EXPECT_EQ(open_hfs(w).error().code, ErrorCode::unsupported);

    TestVolume broken;
    put32(broken.image, block_at(4), 1);  // The last leaf points back to the first.
    MemorySource b(broken.image, 512);
    EXPECT_EQ(open_hfs(b).error().code, ErrorCode::parse);
}

/// Converts Mac Roman to UTF-8.
TEST(Hfs, MacRoman) {
    const std::vector<u8> text{'A', 0x8A, 0xA5, 0xDB, 0xF0};
    EXPECT_EQ(mac_roman_to_utf8(text), "A\xC3\xA4\xE2\x80\xA2\xE2\x82\xAC\xEF\xA3\xBF");
}

/// Reads a catalog of many leaf nodes: 600 files in 6 folders.
TEST(Hfs, ReadsManyLeafNodes) {
    std::vector<test::HfsTestEntry> entries;
    u32 id = 16;
    for (u32 f = 0; f < 6; ++f) {
        const u32 folder = id++;
        entries.push_back({2, folder, "Folder " + std::to_string(f), true, {}});
        for (u32 i = 0; i < 100; ++i) {
            entries.push_back(
                {folder, id++, "File " + std::to_string(i), false, pattern(i * 37 % 3000, static_cast<u8>(i))});
        }
    }
    MemorySource source(test::build_hfs("Many", entries), 2048);
    auto volume = open_hfs(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto& v = volume.value();
    usize files = 0;
    std::string failure;
    ASSERT_TRUE(v.walk([&](const std::string& path, const Entry& e) {
                     if (!e.folder) {
                         ++files;
                         const auto& want = entries[static_cast<usize>(e.id - 16)].data;
                         std::vector<u8> got(static_cast<usize>(e.size));
                         if (!v.read(e, 0, got).ok() || got != want) {
                             failure = path;
                             return false;
                         }
                     }
                     return true;
                 }).ok());
    EXPECT_EQ(files, 600U);
    EXPECT_EQ(failure, "");
    EXPECT_EQ(v.list(v.find("/Folder 3").value()).value().size(), 100U);
}

}  // namespace
}  // namespace dc::fs
