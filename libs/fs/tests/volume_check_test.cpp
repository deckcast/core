// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "volume_checker.hpp"

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Makes a file node whose bytes are (i * 31 + seed) mod 256.
FatNode file(std::string path, u64 size, u8 seed) {
    FatNode node;
    node.path = std::move(path);
    node.size = size;
    node.modified = DateTime{2026, 12, 19, 10, 30, 42, 0};
    node.read = [seed](u64 offset, std::span<u8> out) -> Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = static_cast<u8>((offset + i) * 31 + seed);
        }
        return {};
    };
    return node;
}

/// Makes a folder node.
FatNode folder(std::string path) {
    FatNode node;
    node.path = std::move(path);
    node.folder = true;
    return node;
}

/// Writes a volume of 32 MiB with the NTFS writer: small and large files, a Unicode name, and a folder of 400 files
/// whose index has INDX blocks.
std::vector<u8> written_volume(u32 cluster_bytes = 4096, bool small_in_records = true) {
    std::vector<FatNode> nodes{
        file("readme.txt", 300, 1),
        file("Data/big.bin", 2u << 20U, 2),
        file("Data/second.bin", 300000, 5),
        file("Data/Unicode \xC3\xA9t\xC3\xA9.txt", 5000, 3),
        folder("Empty"),
        folder("Many"),
    };
    for (int i = 0; i < 400; ++i) {
        nodes.push_back(file("Many/file number " + std::to_string(i) + ".dat", static_cast<u64>(i) * 37, 4));
    }
    MemoryDrive drive(u64{32} << 20U);
    NtfsOptions options;
    options.label = "Check";
    options.cluster_bytes = cluster_bytes;
    options.small_files_in_records = small_in_records;
    auto written = write_ntfs(drive, 0, drive.size(), nodes, options);
    EXPECT_TRUE(written.ok()) << written.error().message;
    return drive.bytes();
}

/// Checks bytes as a volume.
ConsistencyReport check(const std::vector<u8>& bytes, const CheckOptions& options = {}) {
    MemorySource source(bytes, 512);
    auto report = check_volume(source, options);
    EXPECT_TRUE(report.ok()) << report.error().message;
    return report.ok() ? std::move(report).value() : ConsistencyReport{};
}

/// Gives the number of findings of a code.
u64 count_of(const ConsistencyReport& report, const std::string& code) {
    for (const auto& [c, n] : report.counts) {
        if (c == code) {
            return n;
        }
    }
    return 0;
}

/// Gives the codes of the report, for a message of a failed test.
std::string codes_of(const ConsistencyReport& report) {
    std::string out;
    for (const auto& f : report.findings) {
        out += f.code + ": " + f.text + "\n";
    }
    return out;
}

/// The places of the test volume, from its boot sector.
struct Places {
    u64 cluster_bytes{0};
    u64 mft{0};     ///< The byte offset of $MFT (the writer gives it one run).
    u64 mirror{0};  ///< The byte offset of $MFTMirr.
    u64 record_bytes{1024};
    u64 volume_bytes{0};
};

/// Reads the places of the boot sector.
Places places_of(const std::vector<u8>& v) {
    Places p;
    const u64 sector = static_cast<u64>(v[11] | (v[12] << 8U));
    p.cluster_bytes = sector * v[13];
    u64 mft_lcn = 0;
    u64 mirror_lcn = 0;
    u64 sectors = 0;
    std::memcpy(&sectors, v.data() + 0x28, 8);
    std::memcpy(&mft_lcn, v.data() + 0x30, 8);
    std::memcpy(&mirror_lcn, v.data() + 0x38, 8);
    p.mft = mft_lcn * p.cluster_bytes;
    p.mirror = mirror_lcn * p.cluster_bytes;
    p.volume_bytes = sectors * sector;
    return p;
}

/// Finds UTF-16LE text in the bytes from an offset, or gives npos.
usize find_utf16(const std::vector<u8>& v, const std::string& ascii, usize from = 0) {
    std::vector<u8> pattern;
    for (const char c : ascii) {
        pattern.push_back(static_cast<u8>(c));
        pattern.push_back(0);
    }
    const auto it = std::search(v.begin() + static_cast<std::ptrdiff_t>(from), v.end(), pattern.begin(), pattern.end());
    return it == v.end() ? std::string::npos : static_cast<usize>(it - v.begin());
}

/// Gives the record number of the first MFT record that holds a UTF-16 name.
u64 record_of(const std::vector<u8>& v, const Places& p, const std::string& name) {
    const usize at = find_utf16(v, name, static_cast<usize>(p.mft));
    return (at - p.mft) / p.record_bytes;
}

/// The volumes of the NTFS writer (clusters of 512 and 4096 bytes, small files in records or not) are clean.
TEST(VolumeCheck, VolumesOfTheWriterAreClean) {
    for (const u32 cluster : {512U, 4096U}) {
        for (const bool small : {true, false}) {
            const auto report = check(written_volume(cluster, small));
            EXPECT_EQ(report.file_system, "NTFS");
            EXPECT_EQ(report.version, "3.1");
            EXPECT_EQ(report.label, "Check");
            EXPECT_TRUE(report.clean());
            EXPECT_EQ(report.count(FindingLevel::warning), 0U) << codes_of(report);
            EXPECT_EQ(report.stats.clusters_marked, report.stats.clusters_found);
            EXPECT_GE(report.stats.index_entries, 406U);
            EXPECT_GE(report.stats.folders, 4U);
        }
    }
}

/// A record whose last sector was not written gives "record-torn".
TEST(VolumeCheck, FindsATornRecord) {
    auto v = written_volume();
    const auto p = places_of(v);
    const u64 record = record_of(v, p, "readme.txt");
    v[static_cast<usize>(p.mft + record * p.record_bytes + 510)] ^= 0xFF;  // The end of the first stride.
    const auto report = check(v);
    EXPECT_FALSE(report.clean());
    EXPECT_EQ(count_of(report, "record-torn"), 1U) << codes_of(report);
    EXPECT_GE(count_of(report, "index-entry-dangling"), 1U) << codes_of(report);
}

/// A changed byte in $MFTMirr gives "mirror-differs".
TEST(VolumeCheck, FindsAMirrorThatDiffers) {
    auto v = written_volume();
    const auto p = places_of(v);
    v[static_cast<usize>(p.mirror + 3 * p.record_bytes + 300)] ^= 0x01;  // Inside record 3 ($Volume).
    const auto report = check(v);
    EXPECT_EQ(count_of(report, "mirror-differs"), 1U) << codes_of(report);
}

/// Clusters of a file that $Bitmap gives as free, and used bits that no file has, give their findings.
TEST(VolumeCheck, FindsBitmapDamage) {
    auto v = written_volume();
    const auto p = places_of(v);
    // $Bitmap is record 6; its data is in its first run. Find the cluster of the bitmap from the check itself: clear
    // the bit of cluster 0 (the boot sector, which $Boot uses) and set the bit of the last cluster (free).
    MemorySource source(v, 512);
    auto clean = check_volume(source);
    ASSERT_TRUE(clean.ok());
    // The bitmap starts with FFh bytes (the system files at the start); find it as the first cluster after $MFT
    // whose first byte has the bit of cluster 0 and that the writer filled: search for the bitmap length pattern.
    const u64 clusters = clean.value().stats.clusters;
    usize bitmap_at = std::string::npos;
    for (u64 c = 1; c < clusters && bitmap_at == std::string::npos; ++c) {
        const usize at = static_cast<usize>(c * p.cluster_bytes);
        // The bitmap: the first bytes are FFh, and the bits after the last cluster are clear.
        if (v[at] == 0xFF && v[at + 1] == 0xFF && at != p.mft && at != p.mirror) {
            u64 set = 0;
            for (u64 b = 0; b < clusters; ++b) {
                set += (v[at + static_cast<usize>(b / 8)] >> (b % 8)) & 1U;
            }
            if (set == clean.value().stats.clusters_marked) {
                bitmap_at = at;
            }
        }
    }
    ASSERT_NE(bitmap_at, std::string::npos);
    v[bitmap_at] &= 0xFE;
    v[bitmap_at + static_cast<usize>((clusters - 1) / 8)] |= static_cast<u8>(1U << ((clusters - 1) % 8));
    const auto report = check(v);
    EXPECT_EQ(count_of(report, "bitmap-free-in-use"), 1U) << codes_of(report);
    EXPECT_EQ(count_of(report, "bitmap-lost"), 1U) << codes_of(report);
    EXPECT_FALSE(report.clean());
}

/// A changed name in a record gives a stale folder entry and a name that no index has.
TEST(VolumeCheck, FindsAStaleIndexEntryAndAnOrphanName) {
    auto v = written_volume();
    const auto p = places_of(v);
    // The name in the INDX block of "Many", not the $FILE_NAME in the record of the file.
    const u64 record = p.mft + record_of(v, p, "file number 123.dat") * p.record_bytes;
    usize at = find_utf16(v, "file number 123.dat", 0);
    while (at != std::string::npos && at >= record && at < record + p.record_bytes) {
        at = find_utf16(v, "file number 123.dat", at + 2);
    }
    ASSERT_NE(at, std::string::npos);
    v[at + 2 * 16] = 'e';  // "file number 123.eat": still in order.
    const auto report = check(v);
    EXPECT_EQ(count_of(report, "index-entry-stale"), 1U) << codes_of(report);
    EXPECT_EQ(count_of(report, "orphan-name"), 1U) << codes_of(report);
}

/// The dirty flag of $Volume gives "volume-dirty", which is a warning.
TEST(VolumeCheck, FindsTheDirtyFlag) {
    auto v = written_volume();
    const auto p = places_of(v);
    // The $VOLUME_INFORMATION value of record 3: 8 zero bytes, the version 3.1, then the flags.
    const usize record = static_cast<usize>(p.mft + 3 * p.record_bytes);
    const u8 version[] = {0, 0, 0, 0, 0, 0, 0, 0, 3, 1};
    const auto it = std::search(v.begin() + static_cast<std::ptrdiff_t>(record),
                                v.begin() + static_cast<std::ptrdiff_t>(record + p.record_bytes), std::begin(version),
                                std::end(version));
    ASSERT_NE(it, v.begin() + static_cast<std::ptrdiff_t>(record + p.record_bytes));
    *(it + 10) |= 0x01;
    // $MFTMirr has record 3 too: change it the same way, so that only the flag is a finding.
    const usize mirror =
        static_cast<usize>(p.mirror + 3 * p.record_bytes) + static_cast<usize>(it - v.begin()) - record;
    v[mirror + 10] |= 0x01;
    const auto report = check(v);
    EXPECT_EQ(count_of(report, "volume-dirty"), 1U) << codes_of(report);
    EXPECT_TRUE(report.clean()) << codes_of(report);
}

/// A changed byte in the backup boot sector gives "boot-backup-differs".
TEST(VolumeCheck, FindsABackupBootSectorThatDiffers) {
    auto v = written_volume();
    const auto p = places_of(v);
    ASSERT_LE(p.volume_bytes + 512, v.size());
    v[static_cast<usize>(p.volume_bytes + 0x48)] ^= 0xFF;  // The serial number of the backup.
    const auto report = check(v);
    EXPECT_EQ(count_of(report, "boot-backup-differs"), 1U) << codes_of(report);
}

/// A changed byte of a security descriptor in $SDS gives its hash finding.
TEST(VolumeCheck, FindsADamagedSecurityDescriptor) {
    auto v = written_volume();
    const auto p = places_of(v);
    // The first entry of $SDS: security ID 256 at offset 0, at the start of a cluster.
    usize sds = std::string::npos;
    for (usize at = 0; at + 20 <= v.size(); at += static_cast<usize>(p.cluster_bytes)) {
        u32 id = 0;
        u64 offset = 1;
        std::memcpy(&id, v.data() + at + 4, 4);
        std::memcpy(&offset, v.data() + at + 8, 8);
        if (id == 0x100 && offset == 0) {
            sds = at;
            break;
        }
    }
    ASSERT_NE(sds, std::string::npos);
    v[sds + 30] ^= 0x01;  // A byte of the descriptor.
    const auto report = check(v);
    EXPECT_EQ(count_of(report, "secure-sds-hash"), 1U) << codes_of(report);
    EXPECT_EQ(count_of(report, "secure-sds-mirror"), 1U) << codes_of(report);
}

/// A file whose folder entry has another name gives a stale entry and an orphan name.
TEST(VolumeCheck, FindsAFileThatTheRootDoesNotReach) {
    auto v = written_volume();
    const auto p = places_of(v);
    // Point the entry of "Data" in the root index to the record of "Empty": "Data" and its files become unreachable,
    // and the entry is stale.
    const u64 data = record_of(v, p, "Data");
    const u64 empty = record_of(v, p, "Empty");
    usize at = find_utf16(v, "Data", 0);
    const u64 record = p.mft + data * p.record_bytes;
    while (at != std::string::npos && at >= record && at < record + p.record_bytes) {
        at = find_utf16(v, "Data", at + 2);
    }
    ASSERT_NE(at, std::string::npos);
    // The key starts 0x42 bytes before the name; the entry (with the file reference) 16 bytes before the key.
    const usize entry = at - 0x42 - 16;
    std::memcpy(v.data() + entry, &empty, 6);
    const auto report = check(v);
    EXPECT_GE(count_of(report, "index-entry-stale"), 1U) << codes_of(report);
    EXPECT_GE(count_of(report, "orphan-name"), 1U) << codes_of(report);
}

/// The report keeps at most max_findings_per_code findings of a code, and counts all of them.
TEST(VolumeCheck, KeepsALimitOfFindingsForEachCode) {
    auto v = written_volume();
    const auto p = places_of(v);
    // Tear 20 records of "Many": each gives a finding, and the report keeps 5 of each code.
    for (int i = 0; i < 20; ++i) {
        const u64 record = record_of(v, p, "file number " + std::to_string(100 + i) + ".dat");
        v[static_cast<usize>(p.mft + record * p.record_bytes + 510)] ^= 0xFF;
    }
    CheckOptions options;
    options.max_findings_per_code = 5;
    const auto report = check(v, options);
    EXPECT_EQ(count_of(report, "record-torn"), 20U);
    EXPECT_EQ(std::count_if(report.findings.begin(), report.findings.end(),
                            [](const Finding& f) { return f.code == "record-torn"; }),
              5);
    EXPECT_EQ(report.count(FindingLevel::problem), count_of(report, "record-torn") +
                                                       count_of(report, "index-entry-dangling") +
                                                       count_of(report, "mft-bitmap-free-in-use"));
    const auto text = consistency_report_text(report);
    EXPECT_NE(text.find("more findings of record-torn"), std::string::npos);
    const auto json = consistency_report_json(report);
    EXPECT_NE(json.find("\"record-torn\":20"), std::string::npos);
    EXPECT_NE(json.find("\"clean\":false"), std::string::npos);
}

/// A set cancel flag stops the check and marks the report as cancelled.
TEST(VolumeCheck, StopsWhenCancelled) {
    const auto v = written_volume();
    std::atomic<bool> cancel{true};
    CheckOptions options;
    options.cancel = &cancel;
    const auto report = check(v, options);
    EXPECT_TRUE(report.cancelled);
}

/// The progress values go up from 0 to 1.
TEST(VolumeCheck, GivesProgress) {
    const auto v = written_volume();
    f64 last = 0;
    CheckOptions options;
    options.progress = [&](f64 value) {
        EXPECT_GE(value, last);
        last = value;
    };
    (void)check(v, options);
    EXPECT_DOUBLE_EQ(last, 1.0);
}

/// A source without a known file system gives unsupported.
TEST(VolumeCheck, RefusesOtherVolumes) {
    MemorySource zeros(std::vector<u8>(1u << 20U, 0), 512);
    EXPECT_FALSE(can_check_volume(zeros));
    auto report = check_volume(zeros);
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::unsupported);
    EXPECT_FALSE(check_ntfs(zeros).ok());
}

/// Changes random bytes of $MFT and the indexes; the check gives findings or an error, but does not crash or loop.
TEST(VolumeCheck, SurvivesDamagedVolumes) {
    const auto good = written_volume();
    std::mt19937 random(2026);
    for (int round = 0; round < 40; ++round) {
        auto bytes = good;
        for (int i = 0; i < 60; ++i) {
            const usize at = random() % (round % 3 == 0 ? bytes.size() : (usize{4} << 20U));
            bytes[at] = static_cast<u8>(random());
        }
        MemorySource source(bytes, 512);
        (void)check_volume(source);
    }
}

/// The ledger finds the ranges that two owners share and joins the used ranges.
TEST(ExtentLedger, FindsOverlapsAndJoinsRanges) {
    detail::ExtentLedger ledger;
    ledger.add(10, 5, 1);   // 10..14
    ledger.add(15, 5, 2);   // 15..19: touches, no overlap
    ledger.add(18, 4, 3);   // 18..21: overlaps owner 2 at 18, 19
    ledger.add(100, 0, 4);  // empty: not kept
    ledger.add(50, 10, 5);  // 50..59
    ledger.add(52, 2, 6);   // inside owner 5
    ledger.finish();
    std::vector<std::vector<u64>> found;
    ledger.overlaps([&](u64 a, u64 b, u64 first, u64 count) { found.push_back({a, b, first, count}); });
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0], (std::vector<u64>{2, 3, 18, 2}));
    EXPECT_EQ(found[1], (std::vector<u64>{5, 6, 52, 2}));
    ASSERT_EQ(ledger.used().size(), 2U);
    EXPECT_EQ(ledger.used()[0].first, 10U);
    EXPECT_EQ(ledger.used()[0].count, 12U);
    EXPECT_EQ(ledger.used_clusters(), 22U);
}

/// for_each_bit_run() gives each run of set and clear bits, across 64-bit words.
TEST(ExtentLedger, FindsBitRuns) {
    std::vector<u8> bitmap(32, 0);
    // Bits 3..9 and 70..200 set.
    for (usize b = 3; b < 10; ++b) {
        bitmap[b / 8] |= static_cast<u8>(1U << (b % 8));
    }
    for (usize b = 70; b < 200; ++b) {
        bitmap[b / 8] |= static_cast<u8>(1U << (b % 8));
    }
    std::vector<std::pair<u64, u64>> set;
    detail::for_each_bit_run(bitmap, 0, 256, true, [&](u64 f, u64 n) { set.emplace_back(f, n); });
    EXPECT_EQ(set, (std::vector<std::pair<u64, u64>>{{3, 7}, {70, 130}}));
    std::vector<std::pair<u64, u64>> clear;
    detail::for_each_bit_run(bitmap, 5, 80, false, [&](u64 f, u64 n) { clear.emplace_back(f, n); });
    EXPECT_EQ(clear, (std::vector<std::pair<u64, u64>>{{10, 60}}));
    EXPECT_EQ(detail::count_set_bits(bitmap, 256), 137U);
    EXPECT_EQ(detail::count_set_bits(bitmap, 5), 2U);
    // A range past the end of the bitmap reads as clear bits.
    std::vector<std::pair<u64, u64>> tail;
    detail::for_each_bit_run(bitmap, 250, 300, false, [&](u64 f, u64 n) { tail.emplace_back(f, n); });
    EXPECT_EQ(tail, (std::vector<std::pair<u64, u64>>{{250, 50}}));
}

}  // namespace
}  // namespace dc::fs
