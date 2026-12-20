// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The boot sector fields of FAT12, FAT16, FAT32 and exFAT that the readers and the consistency checkers share. The
/// FAT fields come from the Microsoft "FAT32 File System Specification" (version 1.03), the exFAT fields from the
/// exFAT file system specification that Microsoft published in 2019.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat_reader.hpp>

#include <algorithm>
#include <span>

namespace dc::fs::detail {

/// The fields of a FAT boot sector (the BIOS parameter block).
struct FatBpb {
    u32 sector_bytes{0};           ///< The bytes of one sector.
    u32 cluster_sectors{0};        ///< The sectors of one cluster.
    u32 reserved{0};               ///< The reserved sectors before the first FAT.
    u32 fats{0};                   ///< The copies of the FAT.
    u32 root_entries{0};           ///< The records of the fixed root folder (0 for FAT32).
    u64 sectors{0};                ///< The sectors of the volume.
    u32 fat_sectors{0};            ///< The sectors of one FAT.
    u32 root_cluster{0};           ///< The first cluster of the root folder (FAT32 only).
    u64 data_sectors{0};           ///< The sectors after the root folder.
    u32 clusters{0};               ///< The clusters of the data region.
    FatType type{FatType::fat12};  ///< The kind of FAT, from the count of clusters.
};

/// Reads and checks the BIOS parameter block of the first 512 bytes of a volume, and finds the FAT type from the
/// count of clusters (section 3.5 of the specification). It gives unsupported for exFAT and parse for a sector that
/// is not a FAT boot sector.
[[nodiscard]] Result<FatBpb> parse_fat_bpb(std::span<const u8> sector);

/// The fields of an exFAT main boot sector.
struct ExfatBoot {
    u32 sector_bytes{0};   ///< The bytes of one sector.
    u32 cluster_bytes{0};  ///< The bytes of one cluster.
    u32 fats{1};           ///< The copies of the FAT: 1, or 2 for TexFAT.
    u64 fat_offset{0};     ///< The byte offset of the first FAT.
    u64 fat_bytes{0};      ///< The bytes of one FAT.
    u64 heap_offset{0};    ///< The byte offset of cluster 2.
    u64 sectors{0};        ///< The sectors of the volume.
    u32 clusters{0};       ///< The clusters of the cluster heap.
    u32 root_cluster{0};   ///< The first cluster of the root folder.
    u32 serial{0};         ///< The volume serial number.
    u16 revision{0};       ///< The revision: major in the high byte.
    u16 flags{0};          ///< The volume flags: bit 1 VolumeDirty, bit 2 MediaFailure.
    u8 percent_in_use{0};  ///< The percent of the clusters in use, or FFh when not known.
};

/// Checks the first 512 bytes of an exFAT volume and gives the fields of the main boot sector: the name, the zero
/// bytes where FAT keeps its BIOS parameter block, the sector and cluster shifts, and the places of the FAT and the
/// cluster heap. It gives parse for a sector that is not exFAT and unsupported for a revision other than 1.
[[nodiscard]] Result<ExfatBoot> parse_exfat_boot(std::span<const u8> sector);

/// Gives the FAT date word of a time: the year from 1980 (bits 9 to 15), the month and the day. A time that is not
/// valid or before 1980 gives 1980-01-01; a time after 2107 gives 2107-12-31.
[[nodiscard]] inline u32 pack_fat_date(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980) {
        return (1U << 5U) | 1U;
    }
    if (d.year > 2107) {
        return (127U << 9U) | (12U << 5U) | 31U;
    }
    return (static_cast<u32>(d.year - 1980) << 9U) | (static_cast<u32>(std::clamp(d.month, 1, 12)) << 5U) |
           static_cast<u32>(std::clamp(d.day, 1, 31));
}

/// Gives the FAT time word of a time: the hour (bits 11 to 15), the minute and the second in 2-second steps. A time
/// outside 1980 to 2107 gives 0.
[[nodiscard]] inline u32 pack_fat_time(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980 || d.year > 2107) {
        return 0;
    }
    return (static_cast<u32>(std::clamp(d.hour, 0, 23)) << 11U) |
           (static_cast<u32>(std::clamp(d.minute, 0, 59)) << 5U) | static_cast<u32>(std::clamp(d.second, 0, 59) / 2);
}

}  // namespace dc::fs::detail
