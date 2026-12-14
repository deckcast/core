// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/session_scan.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The size of a block.
constexpr usize kBlock = 2048;

/// Gives n bytes that count up from a start value.
std::vector<u8> counting(usize n, u8 start) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(start + i * 7);
    }
    return v;
}

/// A disc of three sessions, and the blocks where each one starts.
struct ThreeSessions {
    std::vector<u8> disc;
    std::vector<u64> starts;
};

/// Adds a file of an earlier session to a builder with its old extents, so that the new session keeps the old data.
void keep(IsoVolume& old, IsoBuilder& b, const std::string& path) {
    auto e = old.find(path);
    ASSERT_TRUE(e.ok()) << path;
    ASSERT_TRUE(b.add_existing_file(path, e.value().size, {}, e.value().extents).ok()) << path;
}

/// Appends a session to the disc at the end of the disc plus a gap.
void append(ThreeSessions& d, IsoBuilder& b, const std::string& label, u64 gap = kSessionGap) {
    IsoBuildOptions o;
    o.header.label = label;
    o.session_start = d.disc.size() / kBlock + gap;
    MemorySink sink(2048);
    auto r = b.build(sink, o);
    ASSERT_TRUE(r.ok()) << r.error().message;
    d.disc.resize(static_cast<usize>(o.session_start * kBlock), 0);
    const std::vector<u8> s = sink.take();
    d.disc.insert(d.disc.end(), s.begin(), s.end());
    d.starts.push_back(o.session_start);
}

/// Session 1 has a.txt, b.txt and gone.bin. Session 2 keeps a.txt, writes a new b.txt and drops gone.bin. Session 3
/// keeps a.txt and the new b.txt, and drops c.txt of session 2.
ThreeSessions build_three(u64 last_gap = kSessionGap) {
    ThreeSessions d;
    IsoBuilder first;
    EXPECT_TRUE(first.add_file("/A.TXT", 3000, {}, bytes_reader(counting(3000, 1))).ok());
    EXPECT_TRUE(first.add_file("/DOCS/B.TXT", 100, {}, bytes_reader(counting(100, 2))).ok());
    EXPECT_TRUE(first.add_file("/GONE.BIN", 5000, {}, bytes_reader(counting(5000, 3))).ok());
    IsoBuildOptions o;
    o.header.label = "FIRST";
    MemorySink sink(2048);
    auto r = first.build(sink, o);
    EXPECT_TRUE(r.ok());
    d.disc = sink.take();
    d.starts.push_back(0);

    {
        MemorySource source(d.disc, 2048);
        auto old = open_iso9660(source);
        EXPECT_TRUE(old.ok());
        IsoBuilder second;
        keep(old.value(), second, "/A.TXT");
        EXPECT_TRUE(second.add_file("/DOCS/B.TXT", 200, {}, bytes_reader(counting(200, 9))).ok());
        EXPECT_TRUE(second.add_file("/C.TXT", 50, {}, bytes_reader(counting(50, 5))).ok());
        append(d, second, "SECOND");
    }
    {
        MemorySource source(d.disc, 2048);
        IsoOptions at;
        at.session_start = d.starts[1];
        auto old = open_iso9660(source, at);
        EXPECT_TRUE(old.ok());
        IsoBuilder third;
        keep(old.value(), third, "/A.TXT");
        keep(old.value(), third, "/DOCS/B.TXT");
        append(d, third, "THIRD", last_gap);
    }
    return d;
}

/// Reads all of a recovered file.
std::vector<u8> read_all(BlockSource& source, const RecoveredFile& f) {
    std::vector<u8> data(static_cast<usize>(f.entry.size));
    auto r = read_recovered(source, f, 0, data);
    EXPECT_TRUE(r.ok());
    return data;
}

/// Finds the three sessions from the TOC, and gives the deleted and replaced files of the earlier ones.
TEST(SessionScan, FindsEarlierSessionFiles) {
    ThreeSessions d = build_three();
    MemorySource source(d.disc, 2048);
    auto volumes = find_session_volumes(source, d.starts);
    ASSERT_TRUE(volumes.ok()) << volumes.error().message;
    ASSERT_EQ(volumes.value().size(), 3U);
    EXPECT_EQ(volumes.value()[0].label, "FIRST");
    EXPECT_EQ(volumes.value()[1].label, "SECOND");
    EXPECT_EQ(volumes.value()[2].label, "THIRD");
    EXPECT_EQ(volumes.value()[2].session, 3);
    EXPECT_EQ(volumes.value()[2].start, d.starts[2]);
    EXPECT_TRUE(volumes.value()[1].from_toc);

    auto files = earlier_session_files(source, volumes.value());
    ASSERT_TRUE(files.ok()) << files.error().message;
    std::vector<std::string> seen;
    for (const auto& f : files.value()) {
        seen.push_back(std::to_string(f.session) + " " + f.path + (f.replaced ? " replaced" : ""));
        EXPECT_EQ(f.kind, RecoveredKind::earlier_session);
        EXPECT_EQ(f.confidence, Confidence::high);
    }
    const std::vector<std::string> expected{"1 /DOCS/B.TXT replaced", "1 /GONE.BIN", "2 /C.TXT"};
    EXPECT_EQ(seen, expected);
    ASSERT_EQ(files.value().size(), 3U);
    EXPECT_EQ(read_all(source, files.value()[0]), counting(100, 2));
    EXPECT_EQ(read_all(source, files.value()[1]), counting(5000, 3));
    EXPECT_EQ(read_all(source, files.value()[2]), counting(50, 5));
}

/// Finds the sessions without the TOC: by the gap after each volume, and by the full scan.
TEST(SessionScan, FindsSessionsWithoutTheToc) {
    ThreeSessions d = build_three();
    MemorySource source(d.disc, 2048);
    auto by_gap = find_session_volumes(source, {});
    ASSERT_TRUE(by_gap.ok());
    ASSERT_EQ(by_gap.value().size(), 3U);
    EXPECT_FALSE(by_gap.value()[1].from_toc);
    EXPECT_EQ(by_gap.value()[2].start, d.starts[2]);

    // A session after another gap: only the full scan finds it.
    ThreeSessions odd = build_three(kSessionGap + 300);
    MemorySource odd_source(odd.disc, 2048);
    auto missed = find_session_volumes(odd_source, {});
    ASSERT_TRUE(missed.ok());
    EXPECT_EQ(missed.value().size(), 2U);
    SessionScanOptions full;
    full.full_scan = true;
    auto scanned = find_session_volumes(odd_source, {}, full);
    ASSERT_TRUE(scanned.ok());
    ASSERT_EQ(scanned.value().size(), 3U);
    EXPECT_EQ(scanned.value()[2].start, odd.starts[2]);
    EXPECT_EQ(scanned.value()[2].label, "THIRD");
}

/// Does not count an ISO image that is a file of the disc as a session.
TEST(SessionScan, RefusesAnIsoFileOfTheDisc) {
    IsoBuilder inner;
    ASSERT_TRUE(inner.add_file("/INNER.TXT", 10, {}, bytes_reader(counting(10, 1))).ok());
    MemorySink inner_sink(2048);
    ASSERT_TRUE(inner.build(inner_sink, {}).ok());
    const std::vector<u8> inner_image = inner_sink.take();

    IsoBuilder outer;
    ASSERT_TRUE(outer.add_file("/IMAGE.ISO", inner_image.size(), {}, bytes_reader(inner_image)).ok());
    MemorySink sink(2048);
    ASSERT_TRUE(outer.build(sink, {}).ok());
    std::vector<u8> disc = sink.take();
    MemorySource source(disc, 2048);
    SessionScanOptions full;
    full.full_scan = true;
    auto volumes = find_session_volumes(source, {}, full);
    ASSERT_TRUE(volumes.ok());
    ASSERT_EQ(volumes.value().size(), 1U);
    EXPECT_EQ(volumes.value()[0].start, 0U);
    auto files = earlier_session_files(source, volumes.value());
    ASSERT_TRUE(files.ok());
    EXPECT_TRUE(files.value().empty());
}

/// Refuses a source of another block size, and gives an empty list for an empty disc.
TEST(SessionScan, RefusesBadSources) {
    std::vector<u8> small(4096, 0);
    MemorySource bad(small, 512);
    EXPECT_EQ(find_session_volumes(bad, {}).error().code, ErrorCode::invalid_argument);
    MemorySource blank(small, 2048);
    auto none = find_session_volumes(blank, {0, 5});
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());
}

}  // namespace
}  // namespace dc::fs
