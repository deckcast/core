// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/udf_reader.hpp>
#include <deckcast/fs/volume_header.hpp>

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives n bytes that count up from a start value.
std::vector<u8> counting(usize n, u8 start = 0) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(start + i * 3 + i / 2048);
    }
    return v;
}

/// Builds a volume with folders, Unicode names, a hidden file, an empty file and a file of many blocks.
std::vector<u8> build_volume(UdfRevision revision, bool iso9660, u64 session_start = 0) {
    IsoBuilder b;
    const DateTime d{2026, 12, 13, 4, 30, 0, 60};
    EXPECT_TRUE(b.add_folder("/Docs", d).ok());
    EXPECT_TRUE(b.add_file("/Docs/thesis final version.docx", 5000, d, bytes_reader(counting(5000, 7))).ok());
    EXPECT_TRUE(b.add_file("/Photos/2026/写真 ünïcode.jpg", 4096, d, bytes_reader(counting(4096))).ok());
    EXPECT_TRUE(b.add_file("/secret.txt", 0, d, bytes_reader({}), true).ok());
    EXPECT_TRUE(b.add_file("/sources/install.wim", 300000, d, bytes_reader(counting(300000, 1))).ok());
    for (int i = 0; i < 120; ++i) {
        EXPECT_TRUE(b.add_file("/many/file " + std::to_string(i) + ".txt", 10, d, bytes_reader(counting(10))).ok());
    }
    IsoBuildOptions o;
    o.header = default_header("DeckCast Dub", "Backup 2026", d);
    o.udf = revision;
    o.iso9660 = iso9660;
    o.session_start = session_start;
    MemorySink sink(2048);
    auto r = b.build(sink, o);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    auto bytes = sink.take();
    if (session_start != 0) {
        // The image of a session starts at its first block; the reader gets the blocks before it as zeros.
        bytes.insert(bytes.begin(), static_cast<usize>(session_start * 2048), u8{0});
    }
    return bytes;
}

/// Opens each revision that core writes and reads the files back by path and by walk.
TEST(UdfReader, ReadsEachRevision) {
    for (const auto revision : {UdfRevision::r1_02, UdfRevision::r1_50, UdfRevision::r2_00, UdfRevision::r2_01,
                                UdfRevision::r2_50, UdfRevision::r2_60}) {
        SCOPED_TRACE(static_cast<int>(revision));
        const auto image = build_volume(revision, revision != UdfRevision::r2_01);
        MemorySource source(image, 2048);
        EXPECT_TRUE(has_udf(source));
        auto volume = open_udf(source);
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        auto& v = volume.value();
        EXPECT_EQ(v.info().label, "Backup 2026");
        EXPECT_EQ(v.info().revision, static_cast<u16>(revision));
        EXPECT_EQ(v.info().metadata, static_cast<u16>(revision) >= 0x0250);
        EXPECT_EQ(v.info().block_size, 2048U);

        auto root = v.list(v.root());
        ASSERT_TRUE(root.ok()) << root.error().message;
        std::vector<std::string> names;
        for (const auto& e : root.value()) {
            names.push_back(e.name);
        }
        EXPECT_EQ(names, (std::vector<std::string>{"Docs", "Photos", "secret.txt", "sources", "many"}));

        auto photo = v.find("/Photos/2026/写真 ünïcode.jpg");
        ASSERT_TRUE(photo.ok()) << photo.error().message;
        EXPECT_EQ(photo.value().modified.year, 2026);
        EXPECT_EQ(photo.value().modified.utc_offset_min, 60);
        std::vector<u8> data(4096);
        ASSERT_EQ(v.read(photo.value(), 0, data).value(), 4096U);
        EXPECT_EQ(data, counting(4096));

        auto wim = v.find("/sources/install.wim");
        ASSERT_TRUE(wim.ok());
        EXPECT_EQ(wim.value().size, 300000U);
        std::vector<u8> part(1000);
        ASSERT_EQ(v.read(wim.value(), 250000, part).value(), 1000U);
        const auto all = counting(300000, 1);
        EXPECT_TRUE(std::equal(part.begin(), part.end(), all.begin() + 250000));
        std::vector<u8> tail(100);
        EXPECT_EQ(v.read(wim.value(), 299950, tail).value(), 50U);

        auto secret = v.find("/secret.txt");
        ASSERT_TRUE(secret.ok());
        EXPECT_TRUE(secret.value().hidden);
        EXPECT_EQ(secret.value().size, 0U);
        EXPECT_FALSE(v.find("/Docs/missing").ok());

        usize files = 0;
        usize folders = 0;
        ASSERT_TRUE(v.walk([&](const std::string&, const Entry& e) {
                         (e.folder ? folders : files) += 1;
                         return true;
                     }).ok());
        EXPECT_EQ(files, 124U);
        EXPECT_EQ(folders, 5U);  // Docs, Photos, Photos/2026, sources and many.
    }
}

/// Opens a volume of a session that starts after block 0: the reader finds the anchor at the last block.
TEST(UdfReader, SessionVolume) {
    const auto image = build_volume(UdfRevision::r1_02, true, 300);
    MemorySource whole(image, 2048);
    auto v = open_udf(whole);
    ASSERT_TRUE(v.ok()) << v.error().message;
    auto thesis = v.value().find("/Docs/thesis final version.docx");
    ASSERT_TRUE(thesis.ok());
    std::vector<u8> data(5000);
    ASSERT_EQ(v.value().read(thesis.value(), 0, data).value(), 5000U);
    EXPECT_EQ(data, counting(5000, 7));
}

/// Refuses sources without UDF, and decodes CS0 strings.
TEST(UdfReader, RefusalsAndNames) {
    std::vector<u8> zeros(600 * 2048, 0);
    MemorySource source(zeros, 2048);
    EXPECT_FALSE(has_udf(source));
    auto v = open_udf(source);
    ASSERT_FALSE(v.ok());
    EXPECT_EQ(v.error().code, ErrorCode::parse);

    const std::vector<u8> latin{8, 'c', 'a', 'f', 0xE9};
    EXPECT_EQ(udf_cs0_to_utf8(latin), "caf\xC3\xA9");
    const std::vector<u8> wide{16, 0x00, 'A', 0x5B, 0x57, 0xD8, 0x3D, 0xDE, 0x00};
    EXPECT_EQ(udf_cs0_to_utf8(wide), "A\xE5\xAD\x97\xF0\x9F\x98\x80");
    EXPECT_EQ(udf_cs0_to_utf8({}), "");
    const std::vector<u8> other{254, 'x'};
    EXPECT_EQ(udf_cs0_to_utf8(other), "");
}

}  // namespace
}  // namespace dc::fs
