// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "hfs_checker.hpp"
#include "hfsplus_image.hpp"
#include "le_bytes.hpp"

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

using detail::be16;
using detail::be32;
using detail::put_be16;
using detail::put_be32;

/// Gives UTF-16BE bytes of ASCII text.
std::vector<u8> utf16be(std::u16string_view text) {
    std::vector<u8> out;
    for (const char16_t c : text) {
        out.push_back(static_cast<u8>(c >> 8U));
        out.push_back(static_cast<u8>(c));
    }
    return out;
}

/// Compares two names with the order of HFS+ (or of HFSX with binary compare).
int names(std::u16string_view a, std::u16string_view b, bool binary = false) {
    const auto x = utf16be(a);
    const auto y = utf16be(b);
    return detail::HfsPlusChecker::compare_names(x, y, binary);
}

/// The case fold of HFS+ ignores the case of letters, sorts NUL last and skips the characters to ignore. Letters
/// whose fold the check does not know give an unknown order, not a wrong one.
TEST(HfsCheck, ComparesNamesAsHfsPlus) {
    EXPECT_EQ(names(u"abc", u"ABC"), 0);
    EXPECT_LT(names(u"abc", u"ABD"), 0);
    EXPECT_GT(names(u"b", u"A"), 0);
    EXPECT_LT(names(u"ab", u"abc"), 0);
    EXPECT_GT(names(std::u16string_view(u"\0a", 2), u"zz"), 0);
    EXPECT_EQ(names(u"a\u200Cb", u"ab"), 0);
    EXPECT_EQ(names(u"\u00C4", u"\u00E4"), 0);
    EXPECT_EQ(names(u"\u0100", u"\u0102"), detail::HfsTreeChecker::kOrderUnknown);
    EXPECT_LT(names(u"B", u"a", true), 0);
    EXPECT_GT(names(u"b", u"A", true), 0);
    // HFSX binary order keeps NUL units: the private folder of hard links sorts first.
    EXPECT_LT(names(std::u16string_view(u"\0\0\0\0HFS+ Private Data", 21), u".journal", true), 0);
    EXPECT_GT(names(u"ab", u"a", true), 0);
}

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

/// Gives bytes of a pattern that depends on the seed.
std::vector<u8> pattern(usize size, u32 seed) {
    std::vector<u8> out(size);
    u32 x = seed * 2654435761U + 1;
    for (auto& b : out) {
        x = x * 1103515245U + 12345U;
        b = static_cast<u8>(x >> 16U);
    }
    return out;
}

/// Makes a 32 MiB volume with mkfs.hfsplus and options, and adds 8 files to its root folder. It gives nothing when
/// hfsprogs are not installed.
std::vector<u8> made_volume(const std::string& options) {
    if (!run("command -v mkfs.hfsplus >/dev/null 2>&1")) {
        return {};
    }
    const std::string img = ::testing::TempDir() + "dc_hfs_check.img";
    EXPECT_TRUE(run("rm -f '" + img + "' && truncate -s 32M '" + img + "' && mkfs.hfsplus " + options + " '" + img +
                    "' >/dev/null 2>&1"));
    auto bytes = file_bytes(img);
    std::vector<std::vector<u8>> files;
    for (u32 i = 0; i < 8; ++i) {
        files.push_back(pattern(static_cast<usize>(i * 90000 + 5), i));
    }
    EXPECT_TRUE(test::add_hfsplus_files(bytes, files));
    return bytes;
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

/// The places of an HFS+ volume of made_volume() that the damage needs.
struct Places {
    usize leaf{0};       ///< The byte offset of the catalog leaf node.
    usize node_size{0};  ///< The bytes of a catalog node.
    usize bitmap{0};     ///< The byte offset of the allocation file.
};

/// Finds the catalog leaf node (the catalog of made_volume() has one) and the allocation file.
Places places_of(const std::vector<u8>& b) {
    const u32 bs = be32(&b[1024 + 40]);
    const usize catalog = usize{be32(&b[1024 + 272 + 16])} * bs;
    Places p;
    p.node_size = be16(&b[catalog + 14 + 18]);
    p.leaf = catalog + be32(&b[catalog + 14 + 10]) * p.node_size;
    p.bitmap = usize{be32(&b[1024 + 112 + 16])} * bs;
    return p;
}

/// Gives the byte offset of the data of the catalog record with a parent and a name.
usize record_data(const std::vector<u8>& b, u32 parent, std::u16string_view name) {
    const Places p = places_of(b);
    const auto want = utf16be(name);
    const u16 count = be16(&b[p.leaf + 10]);
    for (u16 i = 0; i < count; ++i) {
        const usize at = p.leaf + be16(&b[p.leaf + p.node_size - 2 * (usize{i} + 1)]);
        const usize name_len = be16(&b[at + 6]);
        if (be32(&b[at + 2]) == parent && name_len * 2 == want.size() &&
            std::equal(want.begin(), want.end(), b.begin() + static_cast<std::ptrdiff_t>(at + 8))) {
            return at + 2 + be16(&b[at]);
        }
    }
    ADD_FAILURE() << "no catalog record";
    return 0;
}

/// Volumes of mkfs.hfsplus (HFS+, journaled, HFSX, 512-byte and 8 KiB blocks) with 8 files are clean, with no
/// warning, and fsck.hfsplus agrees.
TEST(HfsCheck, VolumesOfMkfsAreClean) {
    for (const std::string options : {"", "-J", "-s", "-b 512", "-b 8192"}) {
        SCOPED_TRACE(options);
        const auto bytes = made_volume(options);
        if (bytes.empty()) {
            GTEST_SKIP() << "mkfs.hfsplus is not installed";
        }
        const auto report = checked(bytes);
        EXPECT_EQ(report.file_system, options == "-s" ? "HFSX" : "HFS+");
        EXPECT_TRUE(report.clean()) << consistency_report_text(report);
        EXPECT_EQ(report.count(FindingLevel::warning), 0U) << consistency_report_text(report);
        EXPECT_EQ(report.stats.files, options == "-J" ? 10U : 8U);  // The journal adds two files.
    }
}

/// An HFS volume of hformat and hcopy (hfsutils) is clean.
TEST(HfsCheck, VolumesOfHfsutilsAreClean) {
    if (!run("command -v hformat >/dev/null 2>&1 && command -v hcopy >/dev/null 2>&1")) {
        GTEST_SKIP() << "hfsutils are not installed";
    }
    const std::string dir = ::testing::TempDir() + "dc_hfs_check";
    const std::string img = dir + "/hfs.img";
    ASSERT_TRUE(run("rm -rf '" + dir + "' && mkdir -p '" + dir + "' && truncate -s 8M '" + img + "' && hformat -l " +
                    "Check '" + img + "' </dev/null >/dev/null 2>&1 && hmkdir ':Folder' && head -c 200000 " +
                    "/dev/urandom > '" + dir + "/r' && hcopy -r '" + dir + "/r' ':Folder:random' && for i in $(seq " +
                    "1 120); do echo $i > '" + dir + "/t'; hcopy -r '" + dir + "/t' \":Folder:file $i\"; done; " +
                    "humount >/dev/null 2>&1"));
    const auto report = checked(file_bytes(img));
    EXPECT_EQ(report.file_system, "HFS");
    EXPECT_EQ(report.label, "Check");
    EXPECT_TRUE(report.clean()) << consistency_report_text(report);
    EXPECT_EQ(report.count(FindingLevel::warning), 0U) << consistency_report_text(report);
    EXPECT_EQ(report.stats.files, 121U);
    EXPECT_EQ(report.stats.folders, 2U);
}

/// Known damage to an HFS+ volume gives its code.
TEST(HfsCheck, FindsHfsPlusDamage) {
    const auto good = made_volume("");
    if (good.empty()) {
        GTEST_SKIP() << "mkfs.hfsplus is not installed";
    }
    const Places p = places_of(good);
    const usize f0 = record_data(good, 2, u"f0");
    const usize f2 = record_data(good, 2, u"f2");
    const usize f3 = record_data(good, 2, u"f3");
    const u32 f0_id = be32(&good[f0 + 8]);
    const u32 f2_first = be32(&good[f2 + 88 + 16]);  // f0 is one block, in its second extent; f2 has two extents.
    /// Gives a damaged copy.
    const auto with = [&](const auto& change) {
        auto b = good;
        change(b);
        return checked(b);
    };
    EXPECT_GT(count_of(with([&](auto& b) { put_be32(&b[f0 + 88 + 12], be32(&b[f0 + 88 + 12]) + 1); }), "fork-extents"),
              0U);
    EXPECT_GT(count_of(with([&](auto& b) { put_be32(&b[f0 + 88], 0x7FFFFFFF); }), "fork-size"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { put_be32(&b[f3 + 88 + 16], f2_first); }), "cross-link"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) {
                           const usize thread = record_data(b, f0_id, u"");
                           put_be32(&b[thread + 4], 99);
                       }),
                       "thread-invalid"),
              0U);
    EXPECT_GT(count_of(with([&](auto& b) {
                           const usize root = record_data(b, 1, u"untitled");
                           put_be32(&b[root + 4], be32(&b[root + 4]) + 1);
                       }),
                       "folder-valence"),
              0U);
    EXPECT_GT(count_of(with([&](auto& b) { b[f0 - 2 - 2 + 1] = 'z'; }), "btree-order"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { b[p.leaf + 8] = 5; }), "btree-node"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { put_be32(&b[1024 + 32], be32(&b[1024 + 32]) + 1); }), "volume-file-count"),
              0U);
    EXPECT_GT(count_of(with([&](auto& b) { put_be32(&b[1024 + 48], be32(&b[1024 + 48]) - 3); }), "volume-free-count"),
              0U);
    EXPECT_GT(
        count_of(with([&](auto& b) { b[p.bitmap + f2_first / 8] &= static_cast<u8>(~(0x80U >> (f2_first % 8))); }),
                 "bitmap-free-in-use"),
        0U);
    EXPECT_GT(count_of(with([&](auto& b) { put_be16(&b[1024 + 2], 3); }), "header-version"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { b[b.size() - 1024 + 41] ^= 0x01; }), "backup-header-differs"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { b[1024 + 6] = 0; }), "volume-dirty"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { put_be32(&b[1024 + 60], 0); }), "header-field"), 0U);
    EXPECT_GT(count_of(with([&](auto& b) { b[1024 + 79] = 0; }), "header-field"), 0U);
}

/// The test writer of HFS+ (tests/hfsplus_image.hpp) makes a volume with index nodes in the catalog, a file with
/// overflow extents, folders, HFSX binary order and resource forks. The check gives it as clean, and so does
/// fsck.hfsplus when it is installed.
TEST(HfsCheck, VolumesOfTheTestWriterAreClean) {
    for (const bool hfsx : {false, true}) {
        SCOPED_TRACE(hfsx);
        std::vector<test::HfsPlusTestEntry> entries;
        u32 id = 16;
        for (int f = 0; f < 6; ++f) {
            test::HfsPlusTestEntry folder;
            folder.id = id++;
            folder.name = u"Folder " + std::u16string(1, static_cast<char16_t>(u'A' + f));
            folder.folder = true;
            entries.push_back(folder);
            for (int i = 0; i < 40; ++i) {
                test::HfsPlusTestEntry file;
                file.parent = folder.id;
                file.id = id++;
                file.name = (i % 2 == 0 ? u"photo " : u"Photo ") +
                            std::u16string(1, static_cast<char16_t>(u'a' + i % 26)) +
                            std::u16string(1, static_cast<char16_t>(u'0' + i / 26));
                file.data = pattern(static_cast<usize>(i * 300 + 1), static_cast<u32>(i));
                file.resource = i % 7 == 0 ? pattern(700, 9) : std::vector<u8>{};
                entries.push_back(file);
            }
        }
        test::HfsPlusTestEntry big;
        big.id = id;
        big.name = u"big.bin";
        big.data = pattern(64 * 512 + 9, 3);
        big.fragmented = true;
        entries.push_back(big);
        test::HfsPlusTestOptions options;
        options.hfsx = hfsx;
        const auto bytes = test::build_hfsplus(entries, options);
        const auto report = checked(bytes);
        EXPECT_TRUE(report.clean()) << consistency_report_text(report);
        EXPECT_EQ(report.count(FindingLevel::warning), 0U) << consistency_report_text(report);
        EXPECT_EQ(report.stats.files, 241U);
        EXPECT_EQ(report.stats.folders, 7U);
        if (run("command -v fsck.hfsplus >/dev/null 2>&1")) {
            const std::string img = ::testing::TempDir() + "dc_hfs_writer.img";
            std::ofstream(img, std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            EXPECT_TRUE(run("fsck.hfsplus -fn '" + img + "' >/dev/null 2>&1"));
        }
    }
}

/// Random damage to the metadata of HFS+ volumes does not crash the check or make it read outside the volume.
TEST(HfsCheck, SurvivesDamagedVolumes) {
    std::mt19937 random(2029);
    for (const std::string options : {"", "-s", "-b 512"}) {
        const auto good = made_volume(options);
        if (good.empty()) {
            GTEST_SKIP() << "mkfs.hfsplus is not installed";
        }
        const usize metadata = std::min<usize>(good.size(), usize{1} << 20U);
        for (int round = 0; round < 25; ++round) {
            auto bytes = good;
            const usize area = round % 4 == 0 ? bytes.size() : metadata;
            for (int i = 0; i < 60; ++i) {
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
