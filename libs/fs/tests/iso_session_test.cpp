// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/iso_session.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The size of a block.
constexpr usize kBlock = 2048;

/// The blocks between the end of a session and the start of the next one on a CD (lead-out and lead-in).
constexpr u64 kGap = 11'400;

/// Gives n bytes that count up from a start value.
std::vector<u8> counting(usize n, u8 start) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(start + i * 5);
    }
    return v;
}

/// Reads all of a file of a volume.
std::vector<u8> read_all(IsoVolume& volume, const std::string& path) {
    auto entry = volume.find(path);
    EXPECT_TRUE(entry.ok()) << path;
    if (!entry.ok()) {
        return {};
    }
    std::vector<u8> data(static_cast<usize>(entry.value().size));
    EXPECT_TRUE(volume.read(entry.value(), 0, data).ok());
    return data;
}

/// Writes session 1, then session 2 with a new file, a replaced file and the old files. The disc opens at each
/// session: session 2 has all files, and session 1 is as it was.
TEST(IsoSession, SecondSessionKeepsTheFiles) {
    IsoBuilder first;
    ASSERT_TRUE(first.add_file("/Docs/a.txt", 3000, {}, bytes_reader(counting(3000, 1))).ok());
    ASSERT_TRUE(first.add_file("/Docs/b.txt", 100, {}, bytes_reader(counting(100, 2))).ok());
    ASSERT_TRUE(first.add_file("/empty.bin", 0, {}, bytes_reader({})).ok());
    IsoBuildOptions o;
    o.header.label = "MULTI";
    o.joliet = true;
    MemorySink sink1(2048);
    auto r1 = first.build(sink1, o);
    ASSERT_TRUE(r1.ok()) << r1.error().message;
    std::vector<u8> disc = sink1.take();

    MemorySource source1(disc, 2048);
    auto old = open_iso9660(source1);
    ASSERT_TRUE(old.ok());
    IsoBuilder second;
    ASSERT_TRUE(second.add_file("/Docs/b.txt", 200, {}, bytes_reader(counting(200, 9))).ok());
    ASSERT_TRUE(second.add_file("/new file.txt", 5000, {}, bytes_reader(counting(5000, 4))).ok());
    auto imported = import_session(old.value(), second);
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    EXPECT_EQ(imported.value().files, 2U);
    EXPECT_EQ(imported.value().folders, 1U);
    EXPECT_EQ(imported.value().replaced, 1U);
    EXPECT_EQ(imported.value().bytes, 3000U);

    o.session_start = r1.value().blocks + kGap;
    MemorySink sink2(2048);
    auto r2 = second.build(sink2, o);
    ASSERT_TRUE(r2.ok()) << r2.error().message;
    // Only the new data takes space: a.txt is not in the new session.
    EXPECT_LT(r2.value().blocks * kBlock, r1.value().blocks * kBlock + 5000);
    disc.resize(static_cast<usize>(o.session_start * kBlock), 0);
    const std::vector<u8> s2 = sink2.take();
    disc.insert(disc.end(), s2.begin(), s2.end());

    MemorySource source2(disc, 2048);
    IsoOptions at2;
    at2.session_start = o.session_start;
    auto v2 = open_iso9660(source2, at2);
    ASSERT_TRUE(v2.ok()) << v2.error().message;
    EXPECT_TRUE(v2.value().info().joliet);
    EXPECT_EQ(read_all(v2.value(), "/Docs/a.txt"), counting(3000, 1));
    EXPECT_EQ(read_all(v2.value(), "/Docs/b.txt"), counting(200, 9));
    EXPECT_EQ(read_all(v2.value(), "/new file.txt"), counting(5000, 4));
    auto empty = v2.value().find("/empty.bin");
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(empty.value().size, 0U);
    auto a = v2.value().find("/Docs/a.txt");
    ASSERT_TRUE(a.ok());
    EXPECT_LT(a.value().extents.front().block, r1.value().blocks);

    auto v1 = open_iso9660(source2);
    ASSERT_TRUE(v1.ok());
    EXPECT_EQ(read_all(v1.value(), "/Docs/b.txt"), counting(100, 2));
    EXPECT_FALSE(v1.value().find("/new file.txt").ok());
}

/// Keeps a file of more than one extent, and refuses UDF, bad extents and extents after the session start.
TEST(IsoSession, ExtentsAndErrors) {
    IsoBuilder b;
    ASSERT_TRUE(b.add_existing_file("/BIG.BIN", 6000, {}, {{100, 4096}, {102, 1904}}).ok());
    IsoBuildOptions o;
    o.session_start = 200;
    o.level = 3;
    MemorySink sink(2048);
    auto r = b.build(sink, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    std::vector<u8> disc(200 * kBlock, 0);
    for (usize i = 0; i < 6000; ++i) {
        disc[100 * kBlock + i] = static_cast<u8>(i * 3);
    }
    const std::vector<u8> s = sink.take();
    disc.insert(disc.end(), s.begin(), s.end());
    MemorySource source(disc, 2048);
    IsoOptions at;
    at.session_start = 200;
    auto volume = open_iso9660(source, at);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto big = volume.value().find("/BIG.BIN");
    ASSERT_TRUE(big.ok());
    EXPECT_EQ(big.value().size, 6000U);
    EXPECT_EQ(big.value().extents.size(), 2U);
    const std::vector<u8> data = read_all(volume.value(), "/BIG.BIN");
    ASSERT_EQ(data.size(), 6000U);
    EXPECT_EQ(data[4500], static_cast<u8>(4500 * 3));
    ASSERT_EQ(r.value().file_blocks.size(), 1U);
    EXPECT_EQ(r.value().file_blocks[0].block, 100U);

    o.udf = UdfRevision::r1_02;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::unsupported);
    o.udf = UdfRevision::none;
    o.session_start = 101;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(b.add_existing_file("/X.BIN", 10, {}, {{1, 9}}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(b.add_existing_file("/Y.BIN", 10, {}, {}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(b.add_existing_file("/BIG.BIN", 1, {}, {{1, 1}}).error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::fs
