// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The NTFS test volume of the check and the repair tests: the files, the volume of the NTFS writer, and the places of
/// its structures.

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs::ntfs_volume {

/// Makes a file node whose bytes are (i * 31 + seed) mod 256.
inline FatNode file(std::string path, u64 size, u8 seed) {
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
inline FatNode folder(std::string path) {
    FatNode node;
    node.path = std::move(path);
    node.folder = true;
    return node;
}

/// Writes a volume of 32 MiB with the NTFS writer: small and large files, a Unicode name, and a folder of 400 files
/// whose index has INDX blocks.
inline std::vector<u8> written_volume(u32 cluster_bytes = 4096, bool small_in_records = true) {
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
inline ConsistencyReport check(const std::vector<u8>& bytes, const CheckOptions& options = {}) {
    MemorySource source(bytes, 512);
    auto report = check_volume(source, options);
    EXPECT_TRUE(report.ok()) << report.error().message;
    return report.ok() ? std::move(report).value() : ConsistencyReport{};
}

/// Gives the number of findings of a code.
inline u64 count_of(const ConsistencyReport& report, const std::string& code) {
    for (const auto& [c, n] : report.counts) {
        if (c == code) {
            return n;
        }
    }
    return 0;
}

/// Gives the codes of the report, for a message of a failed test.
inline std::string codes_of(const ConsistencyReport& report) {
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
inline Places places_of(const std::vector<u8>& v) {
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
inline usize find_utf16(const std::vector<u8>& v, const std::string& ascii, usize from = 0) {
    std::vector<u8> pattern;
    for (const char c : ascii) {
        pattern.push_back(static_cast<u8>(c));
        pattern.push_back(0);
    }
    const auto it = std::search(v.begin() + static_cast<std::ptrdiff_t>(from), v.end(), pattern.begin(), pattern.end());
    return it == v.end() ? std::string::npos : static_cast<usize>(it - v.begin());
}

/// Gives the record number of the first MFT record that holds a UTF-16 name.
inline u64 record_of(const std::vector<u8>& v, const Places& p, const std::string& name) {
    const usize at = find_utf16(v, name, static_cast<usize>(p.mft));
    return (at - p.mft) / p.record_bytes;
}

}  // namespace dc::fs::ntfs_volume
