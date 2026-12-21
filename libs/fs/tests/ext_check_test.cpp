// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "../src/ext_meta.hpp"

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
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
/// a long symbolic link, a sparse file, a file with two extents and a large file. Gives the number of regular files
/// (inodes, not names).
u64 make_tree() {
    const std::string tree = work_dir() + "/tree";
    if (!run("test -d '" + tree + "'")) {
        std::string script = "mkdir -p '" + tree + "/Folder A/Sub folder' '" + tree + "/many' && cd '" + tree +
                             "' && head -c 300000 /dev/urandom > 'Folder A/Sub folder/random.bin' && echo small > " +
                             "small.txt && ln small.txt 'Folder A/hard link.txt' && ln -s small.txt symlink && ln -s " +
                             "'Folder A/Sub folder/" + std::string(90, 'x') + "' 'long symlink' && truncate -s 20M " +
                             "sparse.bin && echo end >> sparse.bin && head -c 4096 /dev/urandom > two.bin && truncate "
                             "-s 1M two.bin && " +
                             "head -c 4096 /dev/urandom >> two.bin && for i in $(seq 1 150); do echo $i > \"many/" +
                             "file number $i with a long name.txt\"; done";
        EXPECT_TRUE(run(script));
    }
    return 150 + 4;  // The files of "many", random.bin, small.txt (two names), sparse.bin and two.bin.
}

/// Makes an ext volume of 32 MiB with mke2fs -d and the tree, and gives its bytes. With index, e2fsck -D then gives
/// the folders of more than one block an htree index.
std::vector<u8> made_volume(const std::string& kind, bool index = false) {
    make_tree();
    const std::string img = work_dir() + "/volume.img";
    EXPECT_TRUE(run("rm -f '" + img + "' && mkfs.ext4 -q -F " + kind + " -d '" + work_dir() + "/tree' '" + img +
                    "' 32M >/dev/null 2>&1"));
    if (index) {
        (void)run("e2fsck -fyD '" + img + "' >/dev/null 2>&1");
    }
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
    for (const std::string kind : {"-t ext2", "-t ext3", "-t ext4", "-t ext4 -b 1024",
                                   "-t ext4 -O ^metadata_csum,^64bit,uninit_bg", "-t ext4 index", "-t ext2 index"}) {
        SCOPED_TRACE(kind);
        const bool index = kind.ends_with(" index");
        const auto report = checked(made_volume(index ? kind.substr(0, kind.size() - 6) : kind, index));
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

/// Runs a debugfs request on the bytes of a volume (without writes) and gives its output.
std::string debugfs_out(const std::vector<u8>& bytes, const std::string& request) {
    const std::string img = work_dir() + "/query.img";
    write_file(img, bytes);
    const std::string out = work_dir() + "/query.txt";
    (void)run("debugfs -R '" + request + "' '" + img + "' > '" + out + "' 2>/dev/null");
    const auto text = file_bytes(out);
    return {text.begin(), text.end()};
}

/// Gives the block of the volume of a logical block of a file.
u64 bmap(const std::vector<u8>& bytes, const std::string& path, u64 logical = 0) {
    return std::strtoull(debugfs_out(bytes, "bmap \"" + path + "\" " + std::to_string(logical)).c_str(), nullptr, 10);
}

/// Tells if e2fsck -fn finds no error in the bytes of a volume.
bool e2fsck_clean(const std::vector<u8>& bytes) {
    const std::string img = work_dir() + "/fsck.img";
    write_file(img, bytes);
    return run("e2fsck -fn '" + img + "' >/dev/null 2>&1");
}

/// Gives the byte offset of a name in the bytes of a volume.
usize offset_of(const std::vector<u8>& bytes, std::string_view name) {
    const auto it = std::search(bytes.begin(), bytes.end(), name.begin(), name.end());
    EXPECT_NE(it, bytes.end()) << name;
    return static_cast<usize>(it - bytes.begin());
}

/// One kind of damage: the code that the check gives, and a function that damages the bytes.
struct Damage {
    std::string code;                             ///< The finding code.
    std::function<void(std::vector<u8>&)> apply;  ///< Damages the bytes.
};

/// Gives a damage that runs debugfs commands.
std::function<void(std::vector<u8>&)> by_debugfs(std::string commands) {
    return [commands = std::move(commands)](std::vector<u8>& b) { b = with_debugfs(b, commands); };
}

/// Changes the first letter of a name of "many" to "F" where that moves its hash to the other leaf of the index,
/// which has two leaves: the name is then in the wrong leaf.
void move_to_other_leaf(std::vector<u8>& b, usize root) {
    std::array<u32, 4> seed{};
    std::memcpy(seed.data(), &b[1024 + 0xEC], 16);
    u32 flags = 0;
    std::memcpy(&flags, &b[1024 + 0x160], 4);
    const u32 kind = b[root + 28] + ((flags & 2U) != 0 ? 3U : 0U);
    u32 boundary = 0;
    std::memcpy(&boundary, &b[root + 40], 4);  // The hash of the second entry of the root.
    const auto hash = [&](const std::string& name) {
        return detail::ext::dx_hash(std::span<const u8>(reinterpret_cast<const u8*>(name.data()), name.size()), kind,
                                    seed)
            .value_or(0);
    };
    for (int i = 1; i <= 150; ++i) {
        std::string name = "file number " + std::to_string(i) + " with a long name.txt";
        const bool low = hash(name) < (boundary & ~1U);
        name[0] = 'F';
        if (low != (hash(name) < (boundary & ~1U))) {
            name[0] = 'f';
            b[offset_of(b, name)] = 'F';
            return;
        }
    }
    ADD_FAILURE() << "no name moves to the other leaf";
}

/// The kinds of damage for an ext4 volume with an htree folder (blocks of 4096 bytes).
std::vector<Damage> ext4_damage(const std::vector<u8>& good) {
    const u64 shared = bmap(good, "/Folder A/Sub folder/random.bin");
    const auto folder = static_cast<usize>(bmap(good, "/Folder A"));
    const auto sub = static_cast<usize>(bmap(good, "/Folder A/Sub folder"));
    const auto many = static_cast<usize>(bmap(good, "/many"));
    constexpr usize bs = 4096;
    const auto put16 = [](std::vector<u8>& b, usize at, u16 v) { std::memcpy(&b[at], &v, 2); };
    const auto put32 = [](std::vector<u8>& b, usize at, u32 v) { std::memcpy(&b[at], &v, 4); };
    return {
        {"link-count", by_debugfs("set_inode_field /small.txt links_count 1\n")},
        {"unattached", by_debugfs("unlink \"/Folder A/Sub folder/random.bin\"\n")},
        {"unreachable", by_debugfs("unlink \"/Folder A/Sub folder\"\n")},
        {"dir-entry-dangling", by_debugfs("clri \"/many/file number 1 with a long name.txt\"\n"
                                          "freei \"/many/file number 1 with a long name.txt\"\n")},
        {"inode-bitmap-free-in-use", by_debugfs("freei /small.txt\n")},
        {"extent-header", by_debugfs("set_inode_field \"/Folder A/Sub folder/random.bin\" block[0] 0\n")},
        {"extent-order", by_debugfs("set_inode_field /two.bin block[6] 0\n")},
        {"block-invalid", by_debugfs("set_inode_field /two.bin block[8] 99999999\n")},
        {"inode-checksum", by_debugfs("set_inode_field /small.txt checksum 0x1234\n")},
        {"inode-mode", by_debugfs("set_inode_field /small.txt mode 0170644\n")},
        {"inode-blocks", by_debugfs("set_inode_field /small.txt blocks 40\n")},
        {"inode-dtime", by_debugfs("set_inode_field /small.txt dtime 1700000000\n")},
        {"inode-faddr", by_debugfs("set_inode_field /small.txt faddr 5\n")},
        {"file-size", by_debugfs("set_inode_field /two.bin size 10\n")},
        {"dir-size", by_debugfs("set_inode_field \"/Folder A\" size 8192\n")},
        {"cross-link", by_debugfs("set_inode_field /small.txt block[5] " + std::to_string(shared) + "\n")},
        {"bitmap-free-in-use", by_debugfs("freeb " + std::to_string(shared) + "\n")},
        {"bitmap-lost", by_debugfs("setb 7000\n")},
        {"orphan-list", by_debugfs("ssv last_orphan 99999\n")},
        {"volume-errors", by_debugfs("ssv state 3\n")},
        {"resize-inode", by_debugfs("set_inode_field <7> block[DIND] 0\n")},
        {"quota-inode", by_debugfs("set_inode_field <3> links_count 1\n")},
        {"super-checksum", [](std::vector<u8>& b) { b[1024 + 0x3FC] ^= 0x5AU; }},
        {"group-checksum", [](std::vector<u8>& b) { b[bs + 0x1E] ^= 0x5AU; }},
        {"name-duplicate",
         [](std::vector<u8>& b) { b[offset_of(b, "file number 6 with a long name.txt") + 12] = '5'; }},
        {"htree-hash", [many](std::vector<u8>& b) { move_to_other_leaf(b, many * bs); }},
        {"htree-invalid", [many](std::vector<u8>& b) { b[many * bs + 32] ^= 0x01U; }},
        {"dir-entry", [&, folder](std::vector<u8>& b) { put16(b, folder * bs + 24 + 4, 5); }},
        {"dot-entry", [&, sub](std::vector<u8>& b) { put32(b, sub * bs + 12, 11); }},
        {"dir-entry-type", [folder](std::vector<u8>& b) { b[folder * bs + 24 + 7] = 7; }},
        {"bitmap-padding",
         [](std::vector<u8>& b) {
             u32 at = 0;
             std::memcpy(&at, &b[bs + 4], 4);  // The inode bitmap of group 0.
             b[at * bs + 8192 / 8] = 0;
         }},
        {"inode-bitmap-lost",
         [](std::vector<u8>& b) {
             u32 at = 0;
             std::memcpy(&at, &b[bs + 4], 4);
             b[at * bs + 999] |= 0x80U;  // Inode 8000, past the inodes that the table has initialized.
         }},
    };
}

/// The volumes of mke2fs need no repair: the repair writes nothing.
TEST(ExtRepair, CleanVolumesStayTheSame) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    for (const std::string kind : {"-t ext2", "-t ext3", "-t ext4", "-t ext4 -b 1024"}) {
        SCOPED_TRACE(kind);
        auto bytes = made_volume(kind, true);
        const auto before = bytes;
        const auto report = repaired(bytes);
        EXPECT_TRUE(report.actions.empty()) << repair_report_text(report);
        EXPECT_EQ(report.sectors_written, 0U);
        EXPECT_EQ(bytes, before);
    }
}

/// Each damage of an ext4 volume is repaired: the check gives its code first, a dry run writes nothing, and after the
/// repair the check and e2fsck give a clean volume, a second repair changes nothing, and the file that the damage
/// does not touch keeps its data.
TEST(ExtRepair, RepairsExt4Damage) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    const auto good = made_volume("-t ext4", true);
    ASSERT_NE(debugfs_out(good, "htree many").find("Indirect levels"), std::string::npos) << "many has no index";
    const std::string kept = debugfs_out(good, "cat \"/Folder A/Sub folder/random.bin\"");
    ASSERT_EQ(kept.size(), 300000U);
    for (const auto& damage : ext4_damage(good)) {
        SCOPED_TRACE(damage.code);
        auto b = good;
        damage.apply(b);
        ASSERT_NE(b, good);
        const auto damaged = b;
        auto dry = b;
        const auto planned = repaired(dry, true);
        EXPECT_EQ(dry, damaged) << "a dry run wrote";
        EXPECT_FALSE(planned.actions.empty());
        const auto report = repaired(b);
        EXPECT_GT(count_of(report.before, damage.code), 0U) << consistency_report_text(report.before);
        EXPECT_TRUE(report.repaired()) << repair_report_text(report);
        const auto after = checked(b);
        EXPECT_TRUE(after.clean()) << consistency_report_text(after);
        EXPECT_EQ(after.count(FindingLevel::warning), 0U) << consistency_report_text(after);
        EXPECT_TRUE(e2fsck_clean(b)) << repair_report_text(report);
        const auto again = repaired(b);
        EXPECT_TRUE(again.actions.empty()) << repair_report_text(again);
        if (damage.code != "extent-header" && damage.code != "unattached" && damage.code != "unreachable" &&
            damage.code != "dir-entry") {
            const std::string data = debugfs_out(b, "cat \"/Folder A/Sub folder/random.bin\"");
            EXPECT_TRUE(data == kept) << "random.bin has " << data.size() << " bytes after the repair";
        }
    }
}

/// Damage of the block pointers of ext2 and of volumes with blocks of 1024 bytes is repaired, so that e2fsck agrees.
TEST(ExtRepair, RepairsOtherLayouts) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    for (const std::string kind : {"-t ext2", "-t ext3", "-t ext4 -b 1024", "-t ext4 -O ^metadata_csum,^64bit"}) {
        SCOPED_TRACE(kind);
        const auto good = made_volume(kind, true);
        const u64 shared = bmap(good, "/Folder A/Sub folder/random.bin");
        const bool extents = kind.find("ext4") != std::string::npos;
        std::vector<std::string> damage{
            "unlink \"/Folder A/Sub folder\"\n",
            "freeb " + std::to_string(shared) + "\n",
            "clri \"/many/file number 1 with a long name.txt\"\nfreei \"/many/file number 1 with a long name.txt\"\n",
            extents ? "set_inode_field /small.txt block[5] " + std::to_string(shared) + "\n"
                    : "set_inode_field /small.txt block[0] " + std::to_string(shared) + "\n",
            extents ? "set_inode_field /two.bin block[8] 99999999\n" : "set_inode_field /small.txt block[0] 99999999\n",
        };
        if (!extents) {
            // The indirect block of a file names its own first data block: the file uses the block twice.
            damage.push_back("set_inode_field \"/Folder A/Sub folder/random.bin\" block[IND] " +
                             std::to_string(shared) + "\n");
        }
        for (const auto& commands : damage) {
            SCOPED_TRACE(commands);
            auto b = with_debugfs(good, commands);
            const auto report = repaired(b);
            EXPECT_FALSE(report.before.clean());
            EXPECT_TRUE(report.repaired()) << repair_report_text(report);
            EXPECT_TRUE(e2fsck_clean(b)) << repair_report_text(report);
            EXPECT_TRUE(repaired(b).actions.empty());
        }
    }
}

/// A repair refuses a volume whose journal has changes that are not on the volume.
TEST(ExtRepair, RefusesAJournalToReplay) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    auto bytes = with_debugfs(made_volume("-t ext4"), "feature needs_recovery\n");
    MemoryDrive drive(bytes.size());
    std::copy(bytes.begin(), bytes.end(), drive.bytes().begin());
    const auto report = repair_volume(drive, 0, drive.size());
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::unsupported);
    EXPECT_EQ(drive.bytes(), bytes);
}

/// Random damage to the metadata of ext volumes does not crash the repair, and a repair that ends clean leaves a
/// volume that e2fsck also gives as clean.
TEST(ExtRepair, SurvivesDamagedVolumes) {
    if (!have_e2fsprogs()) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    std::mt19937 random(2029);
    for (const std::string kind : {"-t ext4", "-t ext2"}) {
        const auto good = made_volume(kind, true);
        u32 clean = 0;
        for (int round = 0; round < 12; ++round) {
            auto bytes = good;
            const usize area = std::min<usize>(bytes.size(), round % 3 == 0 ? bytes.size() : usize{3} << 20U);
            for (int i = 0; i < 40; ++i) {
                bytes[random() % area] = static_cast<u8>(random());
            }
            MemoryDrive drive(bytes.size());
            std::copy(bytes.begin(), bytes.end(), drive.bytes().begin());
            auto report = repair_volume(drive, 0, drive.size());
            if (report.ok() && report.value().repaired()) {
                ++clean;
                EXPECT_TRUE(e2fsck_clean(drive.bytes())) << kind << " round " << round << "\n"
                                                         << repair_report_text(report.value());
            }
        }
        EXPECT_GT(clean, 0U) << kind;
    }
}

#endif

/// The htree hashes agree with those that "debugfs dx_hash" of e2fsprogs 1.47 gives.
TEST(ExtCheck, HashesAsE2fsprogs) {
    const auto hash = [](std::string_view name, u32 kind, std::array<u32, 4> seed = {}) {
        return detail::ext::dx_hash(std::span<const u8>(reinterpret_cast<const u8*>(name.data()), name.size()), kind,
                                    seed)
            .value_or(1);
    };
    const std::string long_name(70, 'x');
    const std::string umlaut =
        "Gr\xC3\xBC\xC3\x9F"
        "e";
    EXPECT_EQ(hash("a", 0), 0xE74B53E2U);
    EXPECT_EQ(hash("file number 7 with a long name.txt", 0), 0xDE09D182U);
    EXPECT_EQ(hash(long_name, 0), 0x4B65D2C4U);
    EXPECT_EQ(hash(umlaut, 0), 0x7BBA20CEU);
    EXPECT_EQ(hash("a", 1), 0xD5FA7D7AU);
    EXPECT_EQ(hash("file number 7 with a long name.txt", 1), 0x7D60C1FEU);
    EXPECT_EQ(hash(long_name, 1), 0x43B7AB42U);
    EXPECT_EQ(hash(umlaut, 1), 0x8069ED98U);
    EXPECT_EQ(hash("a", 2), 0x6D0EA4C0U);
    EXPECT_EQ(hash("file number 7 with a long name.txt", 2), 0x89B97A56U);
    EXPECT_EQ(hash(long_name, 2), 0x0C018B94U);
    EXPECT_EQ(hash(umlaut, 2), 0x130DF4A2U);
    EXPECT_EQ(hash("abc", 1, {0x2AD7F73BU, 0x4440F76FU, 0xC870A6ABU, 0xA40B86A0U}), 0x71374934U);
    EXPECT_EQ(hash("a", 6), 1U);  // SipHash is not known.
}

}  // namespace
}  // namespace dc::fs
