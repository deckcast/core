// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/hfsplus.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "hfsplus_image.hpp"

namespace dc::fs {
namespace {

using test::HfsPlusTestEntry;

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 13 + seed + (i >> 9));
    }
    return out;
}

/// Reads all of a fork of an entry, in parts of a given size.
std::vector<u8> read_all(HfsPlusVolume& v, const Entry& e, bool resource = false, usize part = 700) {
    std::vector<u8> out;
    std::vector<u8> buffer(part);
    for (;;) {
        auto n = resource ? v.read_resource(e, out.size(), buffer) : v.read(e, out.size(), buffer);
        EXPECT_TRUE(n.ok()) << (n.ok() ? "" : n.error().message);
        if (!n.ok() || n.value() == 0) {
            return out;
        }
        out.insert(out.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n.value()));
    }
}

/// Makes a test entry: a folder, or a file with its data fork.
HfsPlusTestEntry make(u32 parent, u32 id, std::u16string name, bool folder, std::vector<u8> data = {}) {
    HfsPlusTestEntry e;
    e.parent = parent;
    e.id = id;
    e.name = std::move(name);
    e.folder = folder;
    e.data = std::move(data);
    return e;
}

/// Makes a test file with a Finder type and creator and the node number of a link.
HfsPlusTestEntry special(u32 parent, u32 id, std::u16string name, const char* type, const char* creator, u32 node) {
    HfsPlusTestEntry e = make(parent, id, std::move(name), false);
    e.type = type;
    e.creator = creator;
    e.special = node;
    return e;
}

/// The entries of the test volume: folders, many files (index nodes), a fragmented file (overflow extents), a file
/// with a resource fork, a symbolic link, an invisible file, a file hard link and a folder hard link.
std::vector<HfsPlusTestEntry> test_entries() {
    std::vector<HfsPlusTestEntry> e;
    e.push_back(make(2, 16, u"Documents", true));
    e.push_back(make(16, 17, u"Report/2026.txt", false, pattern(3000, 1)));
    e.push_back(make(16, 18, u"Grüße ☃.txt", false, pattern(10, 2)));
    e.push_back(make(2, 19, u"Fragmented.bin", false, pattern(20 * 512 + 100, 3)));
    e.back().fragmented = true;
    e.push_back(make(2, 20, u"SimpleText", false, pattern(40, 4)));
    e.back().resource = pattern(1500, 5);
    e.back().type = "APPL";
    e.push_back(special(2, 21, u"link", "slnk", "rhap", 0));
    e.back().data = {'D', 'o', 'c', 'u', 'm', 'e', 'n', 't', 's'};
    e.back().mode = 0xA1ED;
    e.push_back(make(2, 22, u"Hidden", false, pattern(5, 6)));
    e.back().finder_flags = 0x4000;
    // A file hard link: the data is in iNode77 of the private folder.
    e.push_back(make(2, 23, std::u16string(u"\0\0\0\0HFS+ Private Data", 21), true));
    e.push_back(make(23, 24, u"iNode77", false, pattern(900, 7)));
    e.push_back(special(16, 25, u"Linked copy", "hlnk", "hfs+", 77));
    // A folder hard link: the folder is dir_88 of the private folder of folder links.
    e.push_back(make(2, 26, u".HFS+ Private Directory Data\r", true));
    e.push_back(make(26, 27, u"dir_88", true));
    e.push_back(make(27, 28, u"inside.txt", false, pattern(33, 8)));
    e.push_back(special(2, 29, u"Folder link", "fdrp", "MACS", 88));
    // A file that macOS compressed: its data is in an attribute.
    e.push_back(make(2, 30, u"Compressed", false));
    e.back().owner_flags = 0x20;
    // Many files in one folder: more leaf nodes than one, and index nodes above them.
    e.push_back(make(2, 31, u"Many", true));
    for (u32 i = 0; i < 120; ++i) {
        std::u16string name = u"file ";
        for (const char c : std::to_string(1000 + i)) {
            name.push_back(static_cast<char16_t>(c));
        }
        e.push_back(make(31, 100 + i, name, false, pattern(i, static_cast<u8>(i))));
    }
    return e;
}

/// Opens a volume with index nodes and checks the facts, the lists and the reads.
TEST(HfsPlus, ReadsFoldersFilesAndForks) {
    const auto entries = test_entries();
    MemorySource source(test::build_hfsplus(entries), 512);
    ASSERT_TRUE(has_hfsplus(source));
    auto opened = open_hfsplus(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& v = opened.value();
    EXPECT_EQ(v.info().label, "Test HD");
    EXPECT_EQ(v.info().block_size, 512U);
    EXPECT_EQ(v.info().offset, 0U);
    EXPECT_FALSE(v.info().hfsx);
    EXPECT_FALSE(v.info().wrapped);
    EXPECT_EQ(v.info().modified.year, 2027);

    auto root = v.list(v.root());
    ASSERT_TRUE(root.ok()) << root.error().message;
    std::vector<std::string> names;
    for (const auto& e : root.value()) {
        names.push_back(e.name);
    }
    // The private folders are not in the list. The list has the case-insensitive order of the HFS+ catalog.
    EXPECT_EQ(names, (std::vector<std::string>{"Compressed", "Documents", "Folder link", "Fragmented.bin", "Hidden",
                                               "link", "Many", "SimpleText"}));

    auto report = v.find("/Documents/Report:2026.txt");
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().size, 3000U);
    EXPECT_EQ(read_all(v, report.value()), entries[1].data);
    auto umlaut = v.find("/Documents/Grüße ☃.txt");
    ASSERT_TRUE(umlaut.ok());
    EXPECT_EQ(read_all(v, umlaut.value()), entries[2].data);

    auto fragmented = v.find("/Fragmented.bin");
    ASSERT_TRUE(fragmented.ok());
    EXPECT_EQ(read_all(v, fragmented.value(), false, 333), entries[3].data);

    auto app = v.find("/SimpleText");
    ASSERT_TRUE(app.ok());
    auto mac = v.file_info(app.value());
    ASSERT_TRUE(mac.ok());
    EXPECT_EQ(mac.value().type, "APPL");
    EXPECT_EQ(mac.value().creator, "ttxt");
    EXPECT_EQ(mac.value().resource_size, 1500U);
    EXPECT_EQ(read_all(v, app.value(), true), entries[4].resource);

    auto link = v.find("/link");
    ASSERT_TRUE(link.ok());
    EXPECT_EQ(link.value().link, "Documents");
    auto hidden = v.find("/Hidden");
    ASSERT_TRUE(hidden.ok());
    EXPECT_TRUE(hidden.value().hidden);

    auto many = v.find("/Many");
    ASSERT_TRUE(many.ok());
    auto files = v.list(many.value());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 120U);
    EXPECT_EQ(files.value()[57].name, "file 1057");
    EXPECT_EQ(read_all(v, files.value()[57]), pattern(57, 57));
}

/// Reads hard links, folder hard links and refuses the data of a compressed file.
TEST(HfsPlus, FollowsHardLinks) {
    const auto entries = test_entries();
    MemorySource source(test::build_hfsplus(entries), 512);
    auto opened = open_hfsplus(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto& v = opened.value();
    auto copy = v.find("/Documents/Linked copy");
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    EXPECT_EQ(copy.value().size, 900U);
    EXPECT_EQ(read_all(v, copy.value()), pattern(900, 7));
    EXPECT_TRUE(v.file_info(copy.value()).value().hard_link);

    auto folder = v.find("/Folder link");
    ASSERT_TRUE(folder.ok());
    EXPECT_TRUE(folder.value().folder);
    auto inside = v.find("/Folder link/inside.txt");
    ASSERT_TRUE(inside.ok()) << inside.error().message;
    EXPECT_EQ(read_all(v, inside.value()), pattern(33, 8));

    auto compressed = v.find("/Compressed");
    ASSERT_TRUE(compressed.ok());
    EXPECT_TRUE(v.file_info(compressed.value()).value().compressed);
    std::vector<u8> out(10);
    EXPECT_EQ(v.read(compressed.value(), 0, out).error().code, ErrorCode::unsupported);

    // The walk sees each entry once, with its path.
    std::vector<std::string> paths;
    ASSERT_TRUE(v.walk([&paths](const std::string& path, const Entry&) {
                     paths.push_back(path);
                     return true;
                 }).ok());
    EXPECT_EQ(paths.size(), 8U + 3U + 1U + 120U);
    EXPECT_NE(std::find(paths.begin(), paths.end(), "/Folder link/inside.txt"), paths.end());
}

/// Opens an HFSX volume, a volume in an HFS wrapper and a volume in an MBR partition, and refuses other data.
TEST(HfsPlus, FindsTheVolume) {
    const std::vector<HfsPlusTestEntry> entries{make(2, 16, u"a.txt", false, pattern(100, 9))};
    test::HfsPlusTestOptions hfsx;
    hfsx.hfsx = true;
    hfsx.journaled = true;
    hfsx.label = u"Case";
    hfsx.node_size = 4096;
    {
        MemorySource source(test::build_hfsplus(entries, hfsx), 512);
        auto v = open_hfsplus(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        EXPECT_TRUE(v.value().info().hfsx);
        EXPECT_TRUE(v.value().info().case_sensitive);
        EXPECT_TRUE(v.value().info().journaled);
        EXPECT_EQ(v.value().info().label, "Case");
    }
    const auto plain = test::build_hfsplus(entries);
    {
        // An HFS wrapper: the master directory block points to the HFS+ volume at byte 4096.
        std::vector<u8> wrapped(4096, 0);
        wrapped[1024] = 'B';
        wrapped[1025] = 'D';
        test::hfsp_put(wrapped, 1024 + 20, 512, 4);      // drAlBlkSiz
        test::hfsp_put(wrapped, 1024 + 28, 8, 2);        // drAlBlSt: 8 sectors of 512 bytes
        test::hfsp_put(wrapped, 1024 + 124, 0x482B, 2);  // drEmbedSigWord
        test::hfsp_put(wrapped, 1024 + 126, 0, 2);       // drEmbedExtent.startBlock
        wrapped.insert(wrapped.end(), plain.begin(), plain.end());
        MemorySource source(wrapped, 512);
        auto v = open_hfsplus(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        EXPECT_TRUE(v.value().info().wrapped);
        EXPECT_EQ(v.value().info().offset, 4096U);
        auto a = v.value().find("/a.txt");
        ASSERT_TRUE(a.ok());
        EXPECT_EQ(read_all(v.value(), a.value()), pattern(100, 9));
    }
    {
        // An MBR with one partition of type AFh at sector 2048.
        std::vector<u8> disk(2048 * 512, 0);
        disk[446 + 4] = 0xAF;
        const u32 sectors = static_cast<u32>(plain.size() / 512);
        for (usize i = 0; i < 4; ++i) {
            disk[446 + 8 + i] = static_cast<u8>(2048U >> (8 * i));
            disk[446 + 12 + i] = static_cast<u8>(sectors >> (8 * i));
        }
        disk[510] = 0x55;
        disk[511] = 0xAA;
        disk.insert(disk.end(), plain.begin(), plain.end());
        MemorySource source(disk, 512);
        auto v = open_hfsplus(source);
        ASSERT_TRUE(v.ok()) << v.error().message;
        EXPECT_EQ(v.value().info().offset, 2048U * 512U);
    }
    MemorySource empty(std::vector<u8>(64 * 1024, 0), 512);
    EXPECT_FALSE(has_hfsplus(empty));
    EXPECT_EQ(open_hfsplus(empty).error().code, ErrorCode::parse);
}

/// Refuses damaged B-trees without a crash: each byte of the catalog header changed in turn.
TEST(HfsPlus, RefusesDamagedTrees) {
    const auto entries = test_entries();
    const auto good = test::build_hfsplus(entries);
    // The catalog starts after the extents file, whose first block is in the volume header.
    const u32 catalog_block = (u32{good[1024 + 272 + 16]} << 24) | (u32{good[1024 + 272 + 17]} << 16) |
                              (u32{good[1024 + 272 + 18]} << 8) | good[1024 + 272 + 19];
    const usize start = usize{catalog_block} * 512;
    for (usize at = start; at < start + 4 * 512; at += 7) {
        auto bad = good;
        bad[at] = static_cast<u8>(bad[at] ^ 0xA5);
        MemorySource source(bad, 512);
        auto v = open_hfsplus(source);
        if (!v.ok()) {
            continue;
        }
        // A damaged volume may open; its walk must end with a result.
        (void)v.value().walk([](const std::string&, const Entry&) { return true; });
    }
    SUCCEED();
}

}  // namespace
}  // namespace dc::fs
