// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small exFAT image writer for the tests and the benchmarks, from the Microsoft "exFAT File System
/// Specification": the main boot sector, one FAT, and entry sets with their checksum. It is not an exFAT writer of
/// dc_fs: it writes only what the reader needs, and no allocation bitmap or up-case table.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace dc::fs::test {

/// An exFAT volume that the tests and the benchmarks make from the specification: sectors of 512 bytes, clusters of
/// 4096 bytes, one FAT at sector 24, and the cluster heap after it.
class ExfatImage {
public:
    static constexpr u32 kCluster = 4096;

    /// Writes the boot sector of a volume of sectors (8 MiB by default), the FAT entries of clusters 0 and 1, and an
    /// empty root folder at cluster 4.
    explicit ExfatImage(u32 sectors = 16384) : bytes(usize{sectors} * 512) {
        fat_sectors_ = (sectors / 8 + 2) * 4 / 512 + 1;
        heap_ = (24 + fat_sectors_ + 7) / 8 * 8;
        clusters_ = (sectors - heap_) / 8;
        bytes[0] = 0xEB;
        bytes[1] = 0x76;
        bytes[2] = 0x90;
        std::memcpy(bytes.data() + 3, "EXFAT   ", 8);
        put64(72, sectors);
        put32(80, 24);            // FatOffset
        put32(84, fat_sectors_);  // FatLength
        put32(88, heap_);         // ClusterHeapOffset
        put32(92, clusters_);     // ClusterCount
        put32(96, 4);             // FirstClusterOfRootDirectory
        put32(100, 0x2026ABCD);   // VolumeSerialNumber
        put16(104, 0x0100);       // FileSystemRevision
        bytes[108] = 9;           // BytesPerSectorShift
        bytes[109] = 3;           // SectorsPerClusterShift
        bytes[110] = 1;           // NumberOfFats
        bytes[510] = 0x55;
        bytes[511] = 0xAA;
        set_fat(0, 0xFFFFFFF8);
        set_fat(1, 0xFFFFFFFF);
        set_fat(4, 0xFFFFFFFF);
        next_ = 5;
    }

    /// Puts a little-endian u16 at a byte offset.
    void put16(usize at, u32 v) {
        bytes[at] = static_cast<u8>(v);
        bytes[at + 1] = static_cast<u8>(v >> 8U);
    }
    /// Puts a little-endian u32 at a byte offset.
    void put32(usize at, u32 v) {
        put16(at, v & 0xFFFFU);
        put16(at + 2, v >> 16U);
    }
    /// Puts a little-endian u64 at a byte offset.
    void put64(usize at, u64 v) {
        put32(at, static_cast<u32>(v));
        put32(at + 4, static_cast<u32>(v >> 32U));
    }

    /// Sets the FAT entry of a cluster.
    void set_fat(u32 cluster, u32 value) { put32(24 * 512 + usize{cluster} * 4, value); }

    /// Gives the byte offset of a cluster.
    [[nodiscard]] usize cluster_at(u32 cluster) const { return (usize{heap_} * 512) + usize{cluster - 2} * kCluster; }

    /// Takes count clusters: one after the other, or every second cluster with a FAT chain when chained.
    u32 allocate(u32 count, bool chained) {
        const u32 first = next_;
        for (u32 i = 0; i < count; ++i) {
            const u32 c = first + (chained ? 2 * i : i);
            if (chained) {
                set_fat(c, i + 1 < count ? c + 2 : 0xFFFFFFFF);
            }
        }
        next_ = first + (chained ? 2 * count : count);
        return first;
    }

    /// Writes data at the clusters of a file (one after the other, or every second cluster when chained).
    void write_data(u32 first, std::span<const u8> data, bool chained) {
        for (usize at = 0; at < data.size(); at += kCluster) {
            const auto c = static_cast<u32>(first + (chained ? 2 : 1) * (at / kCluster));
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(at), std::min<usize>(kCluster, data.size() - at),
                        bytes.begin() + static_cast<std::ptrdiff_t>(cluster_at(c)));
        }
    }

    /// Makes the entry set of a file or a folder: a File entry, a Stream Extension entry and File Name entries, with
    /// the checksum.
    static std::vector<u8> entry_set(const std::u16string& name, u16 attributes, u32 first, u64 size, u64 valid,
                                     bool contiguous) {
        const usize names = (name.size() + 14) / 15;
        std::vector<u8> set((2 + names) * 32, 0);
        const auto put = [&set](usize at, u64 v, usize n) {
            for (usize i = 0; i < n; ++i) {
                set[at + i] = static_cast<u8>(v >> (8 * i));
            }
        };
        set[0] = 0x85;
        set[1] = static_cast<u8>(1 + names);
        put(4, attributes, 2);
        // 2026-12-14 10:30:42 with 1 s more in the 10 ms field, at UTC+01:00.
        put(12, (46U << 25U) | (12U << 21U) | (14U << 16U) | (10U << 11U) | (30U << 5U) | 21U, 4);
        set[21] = 100;
        set[23] = 0x80 | 4;
        set[32] = 0xC0;
        set[33] = static_cast<u8>(0x01 | (contiguous ? 0x02 : 0x00));
        set[35] = static_cast<u8>(name.size());
        put(40, valid, 8);
        put(52, first, 4);
        put(56, size, 8);
        for (usize k = 0; k < names; ++k) {
            set[64 + k * 32] = 0xC1;
            for (usize c = 0; c < 15 && k * 15 + c < name.size(); ++c) {
                put(64 + k * 32 + 2 + 2 * c, name[k * 15 + c], 2);
            }
        }
        u16 sum = 0;
        for (usize i = 0; i < set.size(); ++i) {
            if (i != 2 && i != 3) {
                sum = static_cast<u16>(((sum & 1U) != 0 ? 0x8000U : 0U) + (sum >> 1U) + set[i]);
            }
        }
        put(2, sum, 2);
        return set;
    }

    std::vector<u8> bytes;  ///< The bytes of the volume.

private:
    u32 fat_sectors_{0};
    u32 heap_{0};
    u32 clusters_{0};
    u32 next_{5};
};

}  // namespace dc::fs::test
