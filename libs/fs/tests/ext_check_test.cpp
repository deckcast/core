// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/volume_check.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs {
namespace {

#if !defined(_WIN32)

/// Runs a shell command and tells if it exited with 0.
bool run(const std::string& command) {
    return std::system(command.c_str()) == 0;  // NOLINT(concurrency-mt-unsafe,cert-env33-c): a test of the tools.
}

/// Reads a whole file.
std::vector<u8> file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    std::vector<u8> out(static_cast<usize>(std::max<std::streamoff>(in.tellg(), 0)));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return out;
}

/// Writes a whole file.
void write_file(const std::string& path, const std::vector<u8>& bytes) {
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Tells if mke2fs (with -d), debugfs and e2fsck are installed.
bool have_e2fsprogs() {
    return run("mkfs.ext4 -V >/dev/null 2>&1") && run("debugfs -V >/dev/null 2>&1") && run("e2fsck -V >/dev/null 2>&1");
}

/// The folder of the test files.
std::string work_dir() {
    static const std::string dir = [] {
        std::string d = ::testing::TempDir() + "dc_ext_check";
        EXPECT_TRUE(run("rm -rf '" + d + "' && mkdir -p '" + d + "'"));
        return d;
    }();
    return dir;
}

/// Makes the tree that mke2fs -d copies: folders, 150 files in one folder (a hashed folder), a hard link, a fast and
/// a long symbolic link, a sparse file and a large file. Gives the number of regular files (inodes, not names).
u64 make_tree() {
    const std::string tree = work_dir() + "/tree";
    if (!run("test -d '" + tree + "'")) {
        std::string script = "mkdir -p '" + tree + "/Folder A/Sub folder' '" + tree + "/many' && cd '" + tree +
                             "' && head -c 300000 /dev/urandom > 'Folder A/Sub folder/random.bin' && echo small > " +
                             "small.txt && ln small.txt 'Folder A/hard link.txt' && ln -s small.txt symlink && ln -s " +
                             "'Folder A/Sub folder/" + std::string(90, 'x') + "' 'long symlink' && truncate -s 20M " +
                             "sparse.bin && echo end >> sparse.bin && for i in $(seq 1 150); do echo $i > \"many/" +
                             "file number $i with a long name.txt\"; done";
        EXPECT_TRUE(run(script));
    }
    return 150 + 3;  // The files of "many", random.bin, small.txt (two names) and sparse.bin.
}

/// Makes an ext volume of 32 MiB with mke2fs -d and the tree, and gives its bytes.
std::vector<u8> made_volume(const std::string& kind) {
    make_tree();
    const std::string img = work_dir() + "/volume.img";
    EXPECT_TRUE(run("rm -f '" + img + "' && mkfs.ext4 -q -F " + kind + " -d '" + work_dir() + "/tree' '" + img +
                    "' 32M >/dev/null 2>&1"));
    EXPECT_TRUE(run("e2fsck -fn '" + img + "' >/dev/null 2>&1")) << kind;
    return file_bytes(img);
}

/// Runs debugfs commands on a copy of a volume and gives the changed bytes.
std::vector<u8> with_debugfs(const std::vector<u8>& bytes, const std::string& commands) {
    const std::string img = work_dir() + "/damaged.img";
    write_file(img, bytes);
    write_file(work_dir() + "/commands", std::vector<u8>(commands.begin(), commands.end()));
    EXPECT_TRUE(run("debugfs -w -f '" + work_dir() + "/commands' '" + img + "' >/dev/null 2>&1"));
    return file_bytes(img);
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

/// Volumes that mke2fs makes (ext2, ext3, ext4 with blocks of 1 KiB and 4 KiB, ext4 without metadata checksums) are
/// clean, with no warning, and the check counts all the files.
TEST(ExtCheck, VolumesOfMke2fsAreClean) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    const u64 files = make_tree();
    for (const std::string kind :
         {"-t ext2", "-t ext3", "-t ext4", "-t ext4 -b 1024", "-t ext4 -O ^metadata_csum,^64bit,uninit_bg"}) {
        SCOPED_TRACE(kind);
        const auto report = checked(made_volume(kind));
        EXPECT_TRUE(report.clean()) << consistency_report_text(report);
        EXPECT_EQ(report.count(FindingLevel::warning), 0U) << consistency_report_text(report);
        EXPECT_EQ(report.stats.files, files);
        EXPECT_EQ(report.stats.folders, 5U);  // The root, lost+found, "Folder A", "Sub folder" and "many".
    }
}

/// Known damage that debugfs makes to an ext4 volume gives its code.
TEST(ExtCheck, FindsDamage) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    const auto good = made_volume("-t ext4");
    const std::vector<std::pair<std::string, std::string>> damage{
        {"link-count", "set_inode_field /small.txt links_count 1\n"},
        {"unattached", "unlink \"/Folder A/Sub folder/random.bin\"\n"},
        {"unreachable", "unlink \"/Folder A/Sub folder\"\n"},
        {"dir-entry-dangling",
         "clri \"/many/file number 1 with a long name.txt\"\nfreei \"/many/file number 1 with a long name.txt\"\n"},
        {"inode-bitmap-free-in-use", "freei /small.txt\n"},
        {"extent-header", "set_inode_field \"/Folder A/Sub folder/random.bin\" block[0] 0\n"},
        {"inode-checksum", "set_inode_field /small.txt checksum 0x1234\n"},
        {"inode-mode", "set_inode_field /small.txt mode 0170644\n"},
    };
    for (const auto& [code, commands] : damage) {
        SCOPED_TRACE(code);
        const auto report = checked(with_debugfs(good, commands));
        EXPECT_GT(count_of(report, code), 0U) << consistency_report_text(report);
        EXPECT_FALSE(report.clean());
    }
    auto bytes = good;
    bytes[1024 + 0x3FC] ^= 0x5AU;  // The checksum of the superblock.
    EXPECT_GT(count_of(checked(bytes), "super-checksum"), 0U);
}

/// Random damage to the metadata of ext volumes does not crash the check or make it read outside the volume.
TEST(ExtCheck, SurvivesDamagedVolumes) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    std::mt19937 random(2028);
    for (const std::string kind : {"-t ext4", "-t ext2", "-t ext4 -b 1024"}) {
        const auto good = made_volume(kind);
        for (int round = 0; round < 30; ++round) {
            auto bytes = good;
            const usize area = std::min<usize>(bytes.size(), round % 3 == 0 ? bytes.size() : usize{3} << 20U);
            for (int i = 0; i < 80; ++i) {
                bytes[random() % area] = static_cast<u8>(random());
            }
            MemorySource source(bytes, 512);
            (void)check_volume(source);
        }
    }
}

#endif

}  // namespace
}  // namespace dc::fs
