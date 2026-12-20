// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>
#include <deckcast/fs/volume_format.hpp>
#include <deckcast/fs/volume_writer.hpp>

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

constexpr u64 kMiB = u64{1} << 20U;

/// Gives bytes of a pattern that depends on the seed, so that each file is different.
std::vector<u8> pattern(usize size, u32 seed) {
    std::vector<u8> out(size);
    u32 x = seed * 2654435761U + 1;
    for (auto& b : out) {
        x = x * 1103515245U + 12345U;
        b = static_cast<u8>(x >> 16U);
    }
    return out;
}

/// Opens the reader of the file system of a volume in memory.
Result<std::unique_ptr<Volume>> open_reader(VolumeKind kind, MemorySource& source) {
    switch (kind) {
        case VolumeKind::fat32: {
            auto v = open_fat(source);
            if (!v.ok()) {
                return v.error();
            }
            return std::unique_ptr<Volume>(std::make_unique<FatVolume>(std::move(v).value()));
        }
        case VolumeKind::exfat: {
            auto v = open_exfat(source);
            if (!v.ok()) {
                return v.error();
            }
            return std::unique_ptr<Volume>(std::make_unique<ExfatVolume>(std::move(v).value()));
        }
        case VolumeKind::ntfs: {
            auto v = open_ntfs(source);
            if (!v.ok()) {
                return v.error();
            }
            return std::unique_ptr<Volume>(std::make_unique<NtfsVolume>(std::move(v).value()));
        }
    }
    return fail(ErrorCode::unsupported, "unknown kind");
}

/// Reads all the files of a volume with the reader: path to data. Folders get an entry with the data "<folder>".
std::map<std::string, std::vector<u8>> read_tree(VolumeKind kind, const std::vector<u8>& bytes) {
    std::map<std::string, std::vector<u8>> out;
    MemorySource source(bytes, 512);
    auto volume = open_reader(kind, source);
    EXPECT_TRUE(volume.ok()) << (volume.ok() ? "" : volume.error().message);
    if (!volume.ok()) {
        return out;
    }
    Volume& v = *volume.value();
    std::vector<std::pair<std::string, Entry>> todo{{"", v.root()}};
    while (!todo.empty()) {
        auto [path, folder] = todo.back();
        todo.pop_back();
        auto list = v.list(folder);
        EXPECT_TRUE(list.ok()) << path;
        if (!list.ok()) {
            continue;
        }
        for (const auto& e : list.value()) {
            if (e.name.empty() || e.name[0] == '$' || e.name == "System Volume Information") {
                continue;
            }
            const std::string p = path + "/" + e.name;
            if (e.folder) {
                out[p] = {'<', 'f', '>'};
                todo.emplace_back(p, e);
                continue;
            }
            std::vector<u8> data(static_cast<usize>(e.size));
            if (!data.empty()) {
                auto n = v.read(e, 0, data);
                EXPECT_TRUE(n.ok() && n.value() == data.size()) << p;
            }
            out[p] = std::move(data);
        }
    }
    return out;
}

#if !defined(_WIN32)
/// Runs a command of the shell and tells if it ended with status 0.
bool run(const std::string& command) {
    return std::system(command.c_str()) == 0;  // NOLINT(concurrency-mt-unsafe,cert-env33-c): a test of the tools.
}
#endif

/// Checks a volume image with the consistency check of dc_fs (it must give no problem and no warning), then with the
/// checker of its file system (fsck.vfat, fsck.exfat or ntfsfix -n) when it is installed.
void check_with_tool(VolumeKind kind, const std::vector<u8>& bytes, const std::string& name) {
    {
        MemorySource source(bytes, 512);
        auto report = check_volume(source);
        ASSERT_TRUE(report.ok()) << name << ": " << report.error().message;
        EXPECT_TRUE(report.value().clean() && report.value().count(FindingLevel::warning) == 0)
            << name << ":\n"
            << consistency_report_text(report.value());
    }
#if defined(_WIN32)
    (void)kind;
    (void)bytes;
    (void)name;
#else
    const char* tool = kind == VolumeKind::fat32   ? "fsck.vfat -n"
                       : kind == VolumeKind::exfat ? "fsck.exfat -n"
                                                   : "ntfsfix -n";
    const std::string exe = std::string(tool).substr(0, std::string(tool).find(' '));
    if (!run("command -v " + exe + " >/dev/null 2>&1")) {
        return;
    }
    const std::string file = ::testing::TempDir() + "dc_writer_" + name + ".img";
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    EXPECT_TRUE(run(std::string(tool) + " '" + file + "' >/dev/null 2>&1")) << tool << " " << file;
#endif
}

/// The kinds of the parameterized tests.
class VolumeWriterTest : public ::testing::TestWithParam<VolumeKind> {};

/// Adds folders and files (long names, a name with accents, an empty file, a large file, a folder of 70 files),
/// renames, replaces and deletes on a new volume. The reader must give the same tree, and the checker of the file
/// system must find no error.
TEST_P(VolumeWriterTest, AddsRenamesAndDeletes) {
    const VolumeKind kind = GetParam();
    MemoryDrive drive(64 * kMiB);
    FormatOptions options;
    options.kind = kind;
    options.label = "WRITER";
    ASSERT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
    auto writer = open_volume_writer(drive, 0, drive.size());
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    VolumeWriter& w = *writer.value();
    EXPECT_EQ(w.file_system(), to_string(kind));
    const u64 free_before = w.free_bytes();

    std::map<std::string, std::vector<u8>> want;
    ASSERT_TRUE(w.make_folder("/Music/Live", {}, true).ok());
    want["/Music"] = {'<', 'f', '>'};
    want["/Music/Live"] = {'<', 'f', '>'};
    const auto add = [&](const std::string& path, std::vector<u8> data) {
        auto r = w.add_file(path, data);
        ASSERT_TRUE(r.ok()) << path << ": " << r.error().message;
        want[path] = std::move(data);
    };
    add("/README.TXT", pattern(100, 1));
    add("/Music/Live/Track 01 - Intro with a long name.flac", pattern(300000, 2));
    add("/Music/\xC3\x9cn\xC3\xAF c\xC3\xB6"
        "d\xC3\xA9.txt",
        pattern(5000, 3));
    add("/empty.dat", {});
    add("/big.bin", pattern(static_cast<usize>(5 * kMiB + 17), 4));
    ASSERT_TRUE(w.make_folder("/Many").ok());
    want["/Many"] = {'<', 'f', '>'};
    for (u32 i = 0; i < 70; ++i) {
        add("/Many/File with a long name number " + std::to_string(i) + ".bin", pattern(1000 + i, 10 + i));
    }

    EXPECT_EQ(w.add_file("/README.TXT", pattern(10, 5)).error().code, ErrorCode::conflict);
    AddFileOptions replace;
    replace.replace = true;
    ASSERT_TRUE(w.add_file("/readme.txt", pattern(7000, 6), replace).ok());
    want["/README.TXT"] = pattern(7000, 6);
    ASSERT_TRUE(w.rename("/README.TXT", "Read me first.txt").ok());
    want["/Read me first.txt"] = want["/README.TXT"];
    want.erase("/README.TXT");
    ASSERT_TRUE(w.rename("/Music/Live", "Concerts").ok());
    want["/Music/Concerts"] = {'<', 'f', '>'};
    want["/Music/Concerts/Track 01 - Intro with a long name.flac"] =
        want["/Music/Live/Track 01 - Intro with a long name.flac"];
    want.erase("/Music/Live");
    want.erase("/Music/Live/Track 01 - Intro with a long name.flac");
    EXPECT_EQ(w.rename("/big.bin", "empty.dat").error().code, ErrorCode::conflict);
    EXPECT_EQ(w.remove("/nothing").error().code, ErrorCode::not_found);
    ASSERT_TRUE(w.remove("/Many/File with a long name number 3.bin").ok());
    want.erase("/Many/File with a long name number 3.bin");
    ASSERT_TRUE(w.flush().ok());

    EXPECT_EQ(read_tree(kind, drive.bytes()), want);
    check_with_tool(kind, drive.bytes(), std::string(to_string(kind)) + "_tree");

    // Delete everything: the free space comes back.
    for (const auto* path : {"/Music", "/Many", "/Read me first.txt", "/empty.dat", "/big.bin"}) {
        ASSERT_TRUE(w.remove(path).ok()) << path;
    }
    if (kind == VolumeKind::ntfs) {
        // $MFT and the index of the root folder grew, and NTFS keeps that space, as Windows does.
        EXPECT_LE(free_before - w.free_bytes(), kMiB);
    } else {
        EXPECT_EQ(w.free_bytes(), free_before);
    }
    EXPECT_TRUE(read_tree(kind, drive.bytes()).empty());
    check_with_tool(kind, drive.bytes(), std::string(to_string(kind)) + "_empty");
}

/// A cancel during the data leaves the volume as it was, and a file that does not fit fails with io.
TEST_P(VolumeWriterTest, CancelsAndRefusesAFullVolume) {
    const VolumeKind kind = GetParam();
    MemoryDrive drive(48 * kMiB);
    FormatOptions options;
    options.kind = kind;
    ASSERT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
    auto writer = open_volume_writer(drive, 0, drive.size());
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    VolumeWriter& w = *writer.value();
    const u64 free_before = w.free_bytes();
    std::atomic<bool> cancel{true};
    AddFileOptions stop;
    stop.cancel = &cancel;
    const auto data = pattern(static_cast<usize>(2 * kMiB), 9);
    auto r = w.add_file("/stopped.bin", data, stop);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::conflict);
    EXPECT_EQ(w.free_bytes(), free_before);
    auto too_big = w.add_file("/huge.bin", free_before + kMiB, [](u64, std::span<u8>) -> Result<void> { return {}; });
    ASSERT_FALSE(too_big.ok());
    EXPECT_EQ(too_big.error().code, ErrorCode::io);
    EXPECT_EQ(w.free_bytes(), free_before);
    EXPECT_TRUE(read_tree(kind, drive.bytes()).empty());
}

/// Fills a small volume with files, deletes every other file and adds a file that fits only in the holes: its data
/// goes in a cluster chain. A folder that grows after its next cluster is in use gets a chain too.
TEST_P(VolumeWriterTest, WritesIntoHolesOfAFullVolume) {
    const VolumeKind kind = GetParam();
    MemoryDrive drive(40 * kMiB);
    FormatOptions options;
    options.kind = kind;
    ASSERT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
    auto writer = open_volume_writer(drive, 0, drive.size());
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    VolumeWriter& w = *writer.value();
    std::map<std::string, std::vector<u8>> want;
    ASSERT_TRUE(w.make_folder("/Fill").ok());
    ASSERT_TRUE(w.make_folder("/Grow").ok());
    want["/Fill"] = {'<', 'f', '>'};
    want["/Grow"] = {'<', 'f', '>'};
    const usize piece = static_cast<usize>(256 * 1024);
    u32 count = 0;
    while (w.free_bytes() > 2 * piece) {
        const std::string path = "/Fill/part " + std::to_string(count) + ".bin";
        auto data = pattern(piece, count);
        ASSERT_TRUE(w.add_file(path, data).ok()) << path;
        want[path] = std::move(data);
        ++count;
    }
    for (u32 i = 0; i < count; i += 2) {
        const std::string path = "/Fill/part " + std::to_string(i) + ".bin";
        ASSERT_TRUE(w.remove(path).ok()) << path;
        want.erase(path);
    }
    const auto big = pattern(static_cast<usize>(4 * kMiB + 3), 99);
    ASSERT_TRUE(w.add_file("/Fill/holes.bin", big).ok());
    want["/Fill/holes.bin"] = big;
    for (u32 i = 0; i < 60; ++i) {
        const std::string path = "/Grow/A file name that takes several entries " + std::to_string(i) + ".txt";
        auto data = pattern(10 + i, 500 + i);
        ASSERT_TRUE(w.add_file(path, data).ok()) << path;
        want[path] = std::move(data);
    }
    EXPECT_EQ(read_tree(kind, drive.bytes()), want);
    check_with_tool(kind, drive.bytes(), std::string(to_string(kind)) + "_holes");
}

INSTANTIATE_TEST_SUITE_P(Kinds, VolumeWriterTest,
                         ::testing::Values(VolumeKind::fat32, VolumeKind::exfat, VolumeKind::ntfs),
                         [](const ::testing::TestParamInfo<VolumeKind>& param) {
                             return std::string(to_string(param.param));
                         });

/// Says when an NTFS volume needs a disk check first: a volume with the dirty flag of $Volume (as Windows leaves it
/// after a removal without "Safely remove") is refused, and the writer opens it again when the flag is clear.
TEST(VolumeWriter, NeedsACheckOfADirtyNtfsVolume) {
    MemoryDrive drive(40 * kMiB);
    FormatOptions options;
    options.kind = VolumeKind::ntfs;
    ASSERT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
    auto needs = volume_needs_check(drive, 0, drive.size());
    ASSERT_TRUE(needs.ok()) << needs.error().message;
    EXPECT_FALSE(needs.value());

    // Find the flags of $VOLUME_INFORMATION in record 3 of $MFT and set the dirty bit.
    std::vector<u8> boot(512);
    ASSERT_TRUE(drive.read(0, boot).ok());
    const u64 cluster = u64{boot[0x0B]} | (u64{boot[0x0C]} << 8U);
    const u64 mft = (cluster * boot[0x0D]) * (u64{boot[0x30]} | (u64{boot[0x31]} << 8U) | (u64{boot[0x32]} << 16U));
    const auto record_size = static_cast<s8>(boot[0x40]);
    const u64 rb = record_size < 0 ? u64{1} << static_cast<u32>(-record_size)
                                   : static_cast<u64>(record_size) * cluster * boot[0x0D];
    std::vector<u8> record(static_cast<usize>(rb));
    ASSERT_TRUE(drive.read(mft + 3 * rb, record).ok());
    usize at = static_cast<usize>(record[0x14]) | (static_cast<usize>(record[0x15]) << 8U);
    usize flags = 0;
    while (at + 8 < record.size() && record[at] != 0xFF) {
        const usize length = static_cast<usize>(record[at + 4]) | (static_cast<usize>(record[at + 5]) << 8U);
        if (record[at] == 0x70) {
            flags = at + (static_cast<usize>(record[at + 0x14]) | (static_cast<usize>(record[at + 0x15]) << 8U)) + 0x0A;
            break;
        }
        at += length;
    }
    ASSERT_NE(flags, 0U);
    ASSERT_LT(flags, 0x1FEU);  // Not in the update sequence place of the first sector.
    record[flags] |= 1U;
    ASSERT_TRUE(drive.write(mft + 3 * rb, record).ok());
    needs = volume_needs_check(drive, 0, drive.size());
    ASSERT_TRUE(needs.ok());
    EXPECT_TRUE(needs.value());
    auto refused = open_volume_writer(drive, 0, drive.size());
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::unsupported);

    record[flags] &= static_cast<u8>(~1U);
    ASSERT_TRUE(drive.write(mft + 3 * rb, record).ok());
    EXPECT_FALSE(volume_needs_check(drive, 0, drive.size()).value());
    EXPECT_TRUE(open_volume_writer(drive, 0, drive.size()).ok());
}

/// FAT and exFAT volumes need no check before writes.
TEST(VolumeWriter, NeedsNoCheckOfFatOrExfat) {
    for (const VolumeKind kind : {VolumeKind::fat32, VolumeKind::exfat}) {
        MemoryDrive drive(40 * kMiB);
        FormatOptions options;
        options.kind = kind;
        ASSERT_TRUE(format_volume(drive, 0, drive.size(), options).ok());
        auto needs = volume_needs_check(drive, 0, drive.size());
        ASSERT_TRUE(needs.ok());
        EXPECT_FALSE(needs.value());
    }
#if !defined(_WIN32)
    // chkdsk is a program of Windows; the Windows CI job runs it on a real disk (dc_ntfs_sample --chkdsk).
    EXPECT_FALSE(can_check_removable_volumes());
    EXPECT_EQ(check_removable_volume("/dev/sdz", 0).error().code, ErrorCode::unsupported);
#endif
}

/// can_write_volume() knows a FAT boot sector and refuses zeros.
TEST(VolumeWriter, KnowsTheFileSystems) {
    MemoryDrive drive(40 * kMiB);
    EXPECT_FALSE(can_write_volume(drive, 0));
    EXPECT_EQ(open_volume_writer(drive, 0, drive.size()).error().code, ErrorCode::unsupported);
    ASSERT_TRUE(format_volume(drive, 0, drive.size(), {}).ok());
    EXPECT_TRUE(can_write_volume(drive, 0));
}

}  // namespace
}  // namespace dc::fs
