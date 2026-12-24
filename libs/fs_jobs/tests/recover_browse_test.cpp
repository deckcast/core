// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/fs_jobs/image_browse.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::fs_jobs {
namespace {

using test::read_file;
using test::TestDir;

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 13 + seed + (i >> 9));
    }
    return out;
}

/// Gives the CRC-32 of the PNG specification (ISO 3309) of bytes.
u32 crc32(std::span<const u8> bytes) {
    u32 c = 0xFFFFFFFFU;
    for (const u8 b : bytes) {
        c ^= b;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
        }
    }
    return c ^ 0xFFFFFFFFU;
}

/// Appends a PNG chunk: the length, the type, the data and the CRC of the type and the data.
void add_chunk(std::vector<u8>& png, const char* type, const std::vector<u8>& data) {
    const auto n = static_cast<u32>(data.size());
    png.insert(png.end(),
               {static_cast<u8>(n >> 24U), static_cast<u8>(n >> 16U), static_cast<u8>(n >> 8U), static_cast<u8>(n)});
    const usize start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    const u32 c = crc32(std::span<const u8>(png.data() + start, png.size() - start));
    png.insert(png.end(),
               {static_cast<u8>(c >> 24U), static_cast<u8>(c >> 16U), static_cast<u8>(c >> 8U), static_cast<u8>(c)});
}

/// Gives a PNG file from its chunk structure (the image data is not a valid picture; the search reads only chunks).
std::vector<u8> make_png() {
    std::vector<u8> png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    add_chunk(png, "IHDR", {0, 0, 0, 16, 0, 0, 0, 16, 8, 2, 0, 0, 0});
    add_chunk(png, "IDAT", pattern(3000, 9));
    add_chunk(png, "IEND", {});
    return png;
}

/// The files of the FAT volume, and the PNG file in its free space.
struct FatFiles {
    std::vector<u8> keep = pattern(9000, 1);
    std::vector<u8> notes = pattern(6000, 2);
    std::vector<u8> png = make_png();
};

/// Makes a FAT32 volume of 64 MiB with KEEP.BIN and notes.txt, deletes notes.txt as a system does (E5h over the first
/// byte of its records, zeros in the FAT for its clusters), and writes a PNG file into the free space.
fs::MemoryDrive make_deleted_volume(const FatFiles& files) {
    fs::MemoryDrive drive(u64{64} << 20U);
    /// Gives the reader of a file.
    const auto reader = [](const std::vector<u8>& data) {
        /// Copies bytes of the file.
        return [&data](u64 offset, std::span<u8> out) -> Result<void> {
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return {};
        };
    };
    const std::vector<fs::FatNode> nodes{
        {"KEEP.BIN", false, files.keep.size(), {}, reader(files.keep)},
        {"notes.txt", false, files.notes.size(), {}, reader(files.notes)},
    };
    fs::Fat32Options options;
    options.label = "RECOVER";
    auto report = fs::write_fat32(drive, 0, drive.size(), nodes, options);
    EXPECT_TRUE(report.ok());
    if (!report.ok()) {
        return drive;
    }
    const auto& layout = report.value().layout;
    auto& bytes = drive.bytes();
    // The records of notes.txt in the root folder (cluster 2): its long name records, then "NOTES   TXT".
    const usize root = static_cast<usize>(layout.cluster_offset(2));
    for (usize at = root; at < root + layout.cluster_bytes(); at += 32) {
        if (std::memcmp(bytes.data() + at, "NOTES   TXT", 11) == 0) {
            bytes[at] = 0xE5;
            for (usize lfn = at; lfn > root && bytes[lfn - 32 + 11] == 0x0F; lfn -= 32) {
                bytes[lfn - 32] = 0xE5;
            }
        }
    }
    const u32 first = report.value().files[1].first_cluster;
    const u32 clusters = static_cast<u32>((files.notes.size() + layout.cluster_bytes() - 1) / layout.cluster_bytes());
    for (u32 c = first; c < first + clusters; ++c) {
        for (u32 fat = 0; fat < 2; ++fat) {
            const usize entry = (usize{layout.reserved_sectors} + usize{fat} * layout.fat_sectors) * 512 + usize{c} * 4;
            std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(entry), 4, u8{0});
        }
    }
    std::copy(files.png.begin(), files.png.end(), bytes.end() - (std::ptrdiff_t{4} << 20));
    return drive;
}

/// Finds the deleted file and the lost PNG file of a FAT volume in a VHD, and extracts them.
TEST(RecoverBrowse, FindsDeletedAndLostFilesOfAFatVolume) {
    TestDir dir;
    const FatFiles files;
    auto drive = make_deleted_volume(files);
    fs::MemorySource disk(drive.bytes(), 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(dir.path() / "volume.vhd", disk, vhd).ok());
    auto browser = open_image_browser(dir.path() / "volume.vhd");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_FALSE(browser.value()->stat("/notes.txt").ok());

    RecoverScan scan;
    scan.lost = true;
    auto found = browser.value()->find_recoverable(scan);
    ASSERT_TRUE(found.ok()) << found.error().message;
    const auto& entries = found.value().entries;
    ASSERT_EQ(entries.size(), 2U);
    EXPECT_EQ(entries[0].path, "/notes.txt");
    EXPECT_EQ(entries[0].kind, fs::RecoveredKind::deleted);
    EXPECT_EQ(entries[0].confidence, fs::Confidence::high);
    EXPECT_EQ(entries[0].size, files.notes.size());
    EXPECT_EQ(entries[1].kind, fs::RecoveredKind::lost);
    EXPECT_EQ(entries[1].size, files.png.size());
    EXPECT_EQ(entries[1].offset, drive.size() - (u64{4} << 20U));
    ASSERT_EQ(found.value().skipped.size(), 1U);  // No sessions on FAT.

    std::vector<u8> head(8);
    auto n = browser.value()->read_recovered(1, 0, head);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), 8U);
    EXPECT_EQ(head[1], 'P');
    EXPECT_EQ(browser.value()->read_recovered(2, 0, head).error().code, ErrorCode::invalid_argument);

    const auto out = dir.path() / "out";
    auto report = browser.value()->extract_recovered({0, 1}, out);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().files, 2U);
    EXPECT_TRUE(report.value().failed.empty());
    EXPECT_EQ(read_file(out / "Deleted files" / "notes.txt"), files.notes);
    EXPECT_EQ(read_file(out / "Lost files" / std::filesystem::path(entries[1].path).filename()), files.png);
    // A second extract does not write over the first one.
    ASSERT_TRUE(browser.value()->extract_recovered({0}, out).ok());
    EXPECT_EQ(read_file(out / "Deleted files" / "notes (2).txt"), files.notes);

    std::atomic<bool> cancel{true};
    EXPECT_EQ(browser.value()->find_recoverable(scan, &cancel).error().code, ErrorCode::conflict);
    EXPECT_EQ(browser.value()->extract_recovered({0}, out).error().code, ErrorCode::invalid_argument);
}

/// Writes a disc of two sessions into an ISO file: session 2 keeps a.txt, writes a new b.txt and drops c.txt.
void write_two_sessions(const std::filesystem::path& file) {
    fs::IsoBuilder first;
    EXPECT_TRUE(first.add_file("/A.TXT", 3000, {}, fs::bytes_reader(pattern(3000, 1))).ok());
    EXPECT_TRUE(first.add_file("/B.TXT", 100, {}, fs::bytes_reader(pattern(100, 2))).ok());
    EXPECT_TRUE(first.add_file("/C.TXT", 5000, {}, fs::bytes_reader(pattern(5000, 3))).ok());
    fs::IsoBuildOptions o;
    o.header.label = "FIRST";
    fs::MemorySink sink1(2048);
    auto r1 = first.build(sink1, o);
    ASSERT_TRUE(r1.ok());
    std::vector<u8> disc = sink1.take();
    fs::MemorySource source(disc, 2048);
    auto old = fs::open_iso9660(source);
    ASSERT_TRUE(old.ok());
    auto a = old.value().find("/A.TXT");
    ASSERT_TRUE(a.ok());
    fs::IsoBuilder second;
    ASSERT_TRUE(second.add_existing_file("/A.TXT", a.value().size, {}, a.value().extents).ok());
    ASSERT_TRUE(second.add_file("/B.TXT", 200, {}, fs::bytes_reader(pattern(200, 4))).ok());
    o.header.label = "SECOND";
    o.session_start = r1.value().blocks + fs::kSessionGap;
    fs::MemorySink sink2(2048);
    ASSERT_TRUE(second.build(sink2, o).ok());
    disc.resize(static_cast<usize>(o.session_start) * 2048, 0);
    const std::vector<u8> s2 = sink2.take();
    disc.insert(disc.end(), s2.begin(), s2.end());
    auto out = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(out.ok());
    ASSERT_TRUE(out.value()->write(0, disc).ok());
}

/// Finds the files that the second session of a disc deleted or replaced, and extracts them into "Session 1".
TEST(RecoverBrowse, FindsFilesOfEarlierSessions) {
    TestDir dir;
    write_two_sessions(dir.path() / "multi.iso");
    auto browser = open_image_browser(dir.path() / "multi.iso");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    auto found = browser.value()->find_recoverable({});
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().sessions, 2);
    ASSERT_EQ(found.value().skipped.size(), 1U);  // No deleted records on ISO 9660.
    const auto& entries = found.value().entries;
    ASSERT_EQ(entries.size(), 2U);
    EXPECT_EQ(entries[0].path, "/B.TXT");
    EXPECT_TRUE(entries[0].replaced);
    EXPECT_EQ(entries[0].session, 1);
    EXPECT_EQ(entries[1].path, "/C.TXT");
    EXPECT_FALSE(entries[1].replaced);
    EXPECT_EQ(entries[1].kind, fs::RecoveredKind::earlier_session);

    const auto out = dir.path() / "out";
    auto report = browser.value()->extract_recovered({0, 1}, out);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(read_file(out / "Session 1" / "B.TXT"), pattern(100, 2));
    EXPECT_EQ(read_file(out / "Session 1" / "C.TXT"), pattern(5000, 3));
}

}  // namespace
}  // namespace dc::fs_jobs
