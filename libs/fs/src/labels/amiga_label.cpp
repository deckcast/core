// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The Amiga Rigid Disk Block (<devices/hardblocks.h>), big-endian, in one of the first 16 blocks. The RDB starts a
/// list of partition blocks ('PART'), each with a DOS environment: the cylinders of the partition, its DOS type and
/// its device name. The RDB also starts the lists of file system drivers ('FSHD' and 'LSEG'), bad blocks and boot
/// blocks; the writer keeps these lists and does not put partition blocks over their blocks. Each block has a
/// checksum: its 32-bit words add up to 0.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>
#include <cstdio>
#include <set>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::be32;
using detail::put_be32;
using detail::source_bytes;

/// The ids of the blocks.
constexpr u32 kRdsk = 0x5244534B;
constexpr u32 kPart = 0x50415254;
constexpr u32 kFshd = 0x46534844;
/// The end of a list.
constexpr u32 kEnd = 0xFFFFFFFF;
/// The blocks where a reader looks for the RDB.
constexpr u32 kRdbBlocks = 16;
/// The most partitions (as GNU Parted).
constexpr u32 kMaxPartitions = 128;
/// The blocks that a new RDB keeps for itself (GNU Parted: 16 + 2 x 128 + 2).
constexpr u64 kReservedBlocks = 275;
/// The byte offsets of the RDB fields.
constexpr usize kBadBlocks = 24;
constexpr usize kPartitions = 28;
constexpr usize kFileSystems = 32;
constexpr usize kDriveInit = 36;
constexpr usize kBootBlocks = 40;
constexpr usize kRdbCylinders = 64;
constexpr usize kRdbSectors = 68;
constexpr usize kRdbHeads = 72;
constexpr usize kBlocksHigh = 132;
constexpr usize kLowCylinder = 136;
constexpr usize kHighCylinder = 140;
constexpr usize kCylinderBlocks = 144;
constexpr usize kHighRdskBlock = 152;
/// The byte offsets of the partition block fields.
constexpr usize kNext = 16;
constexpr usize kFlags = 20;
constexpr usize kDriveName = 36;
constexpr usize kSurfaces = 140;
constexpr usize kSectorsPerBlock = 144;
constexpr usize kBlocksPerTrack = 148;
constexpr usize kLowCyl = 164;
constexpr usize kHighCyl = 168;
constexpr usize kDosType = 192;

/// The DOS types. The first row is the type of a new partition without another type.
constexpr LabelType kTypes[] = {
    {0x4C4E5800, "", 0x83, "Linux"},
    {0x53575000, "", 0x82, "Linux swap"},
    {0x45585403, "", 0, "Linux ext3"},
    {0x46415401, "", 0x0C, "FAT32"},
    {0x46415401, "", 0x0B, ""},
    {0x46415400, "", 0x0E, "FAT16"},
    {0x46415400, "", 0x06, ""},
    {0x46415400, "", 0x04, ""},
    {0x46415400, "", 0x01, ""},
    {0x4E544653, "", 0x07, "NTFS"},
    {0x48465300, "", 0xAF, "HFS"},
    {0x444F5300, "", 0, "DOS\\0 (OFS)"},
    {0x444F5301, "", 0, "DOS\\1 (FFS)"},
    {0x444F5302, "", 0, "DOS\\2 (OFS international)"},
    {0x444F5303, "", 0, "DOS\\3 (FFS international)"},
    {0x444F5304, "", 0, "DOS\\4 (OFS directory cache)"},
    {0x444F5305, "", 0, "DOS\\5 (FFS directory cache)"},
    {0x444F5306, "", 0, "DOS\\6 (OFS long names)"},
    {0x444F5307, "", 0, "DOS\\7 (FFS long names)"},
    {0x50465303, "", 0, "PFS\\3"},
    {0x53465300, "", 0, "SFS\\0"},
    {0x58465300, "", 0, "XFS"},
    {0x52465300, "", 0, "ReiserFS"},
    {0x4A465300, "", 0, "JFS"},
};

/// Gives the sum of the first `longs` big-endian 32-bit words of a block (at most 128).
u32 block_sum(const u8* block, u32 longs) noexcept {
    u32 sum = 0;
    for (u32 i = 0; i < std::min<u32>(longs, 128); ++i) {
        sum += be32(block + i * 4);
    }
    return sum;
}

/// Sets the checksum of a block (its third word), so that its first 64 words add up to 0.
void seal(u8* block) {
    put_be32(block + 4, 64);
    put_be32(block + 8, 0);
    put_be32(block + 8, 0U - block_sum(block, 64));
}

/// Gives the text of a BCPL string (a length byte, then the bytes).
std::string bstr(const u8* p, usize size) {
    const usize length = std::min<usize>(p[0], size - 1);
    return detail::fixed_text(p + 1, length);
}

/// Writes a BCPL string into a field.
void put_bstr(u8* p, usize size, std::string_view text) {
    const usize length = std::min(text.size(), size - 1);
    std::fill_n(p, size, u8{0});
    p[0] = static_cast<u8>(length);
    std::copy_n(text.begin(), length, p + 1);
}

/// Gives the block at a number in the bytes before the write, or nullptr when the caller did not give it.
const u8* old_block(const TableWriteOptions& options, u64 block) {
    const auto b = previous_bytes(options, block * 512, 512);
    return b.empty() ? nullptr : b.data();
}

/// The rules of the Amiga RDB: up to 128 partitions on whole cylinders, after the blocks of the RDB.
class AmigaScheme final : public TypedScheme {
public:
    /// Uses the DOS types.
    AmigaScheme() noexcept : TypedScheme(kTypes, false) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<AmigaScheme>(*this); }
    /// Gives amiga.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::amiga; }
    /// Gives the first cylinder after the blocks of the RDB.
    [[nodiscard]] u64 first_usable(const PartitionLayout& layout) const noexcept override {
        const u64 cylinder = std::max<u64>(1, layout.cylinder_sectors());
        return (reserved_blocks_ + cylinder - 1) / cylinder * cylinder;
    }
    /// Gives 128.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kMaxPartitions; }
    /// Gives 31: the device name is a BCPL string of 32 bytes.
    [[nodiscard]] usize max_name_bytes() const noexcept override { return 31; }
    /// Gives true.
    [[nodiscard]] bool uses_cylinders() const noexcept override { return true; }
    /// Gives true: the DOS environment gives the low and the high cylinder.
    [[nodiscard]] bool whole_cylinder_ends() const noexcept override { return true; }
    /// Gives 65535.
    [[nodiscard]] u32 max_heads() const noexcept override { return 0xFFFF; }
    /// Gives 65535.
    [[nodiscard]] u32 max_track_sectors() const noexcept override { return 0xFFFF; }

    /// Keeps the block of the RDB and the blocks that it keeps for itself.
    void adopt(const PartitionTable& table) override {
        if (table.label_ranges.size() >= 2) {
            rdb_block_ = table.label_ranges[0].first / 512;
            reserved_blocks_ =
                std::max<u64>(rdb_block_ + 1, table.label_ranges[1].first / 512 + table.label_ranges[1].second / 512);
        }
    }

    /// Gives "LNX\0" style text for a DOS type that the table does not have.
    [[nodiscard]] std::string unknown_text(const LayoutEntry& entry) const override {
        std::string out;
        for (int shift = 24; shift >= 0; shift -= 8) {
            const auto c = static_cast<u8>(entry.type_code >> static_cast<u32>(shift));
            if (c >= 0x20 && c < 0x7F) {
                out.push_back(static_cast<char>(c));
            } else {
                out += "\\" + std::to_string(c);
            }
        }
        return out;
    }

    /// Gives the RDB and a partition block for each partition. The partition blocks go in free blocks of the RDB area.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        const u64 cylinder = layout.cylinder_sectors();
        const u64 area_end = first_usable(layout);
        std::vector<u8> rdb(512, 0);
        const u8* old = old_block(options, rdb_block_);
        const bool keep = old != nullptr && be32(old) == kRdsk;
        std::set<u64> used{rdb_block_};
        std::vector<const u8*> old_parts;
        if (keep) {
            std::copy_n(old, 512, rdb.begin());
            // Keep the blocks of the other lists, and find the old partition blocks for their DOS environments.
            const auto walk = [&](u32 first, bool keep_blocks, auto&& self) -> void {
                std::set<u64> seen;
                for (u64 b = first; b != kEnd && seen.insert(b).second && seen.size() < 4096;) {
                    if (keep_blocks) {
                        used.insert(b);
                    }
                    const u8* block = old_block(options, b);
                    if (block == nullptr) {
                        return;
                    }
                    if (!keep_blocks) {
                        old_parts.push_back(block);
                    }
                    if (keep_blocks && be32(block) == kFshd) {
                        self(be32(block + 72), true, self);  // The LSEG blocks of the driver.
                    }
                    b = be32(block + kNext);
                }
            };
            walk(be32(old + kBadBlocks), true, walk);
            walk(be32(old + kFileSystems), true, walk);
            walk(be32(old + kBootBlocks), true, walk);
            if (be32(old + kDriveInit) != kEnd) {
                used.insert(be32(old + kDriveInit));
            }
            walk(be32(old + kPartitions), false, walk);
        } else {
            put_be32(rdb.data(), kRdsk);
            put_be32(rdb.data() + 16, 512);  // rdb_BlockBytes.
            for (const usize list : {kBadBlocks, kPartitions, kFileSystems, kDriveInit, kBootBlocks}) {
                put_be32(rdb.data() + list, kEnd);
            }
            const u32 cylinders = static_cast<u32>(layout.disk_sectors() / cylinder);
            put_be32(rdb.data() + 80, cylinders);   // rdb_Park.
            put_be32(rdb.data() + 96, cylinders);   // rdb_WritePreComp.
            put_be32(rdb.data() + 100, cylinders);  // rdb_ReducedWrite.
            put_be32(rdb.data() + kBlocksHigh, static_cast<u32>(area_end - 1));
        }
        const u32 cylinders = static_cast<u32>(std::min<u64>(layout.disk_sectors() / cylinder, 0xFFFFFFFFULL));
        put_be32(rdb.data() + kRdbCylinders, cylinders);
        put_be32(rdb.data() + kRdbSectors, layout.track_sectors());
        put_be32(rdb.data() + kRdbHeads, layout.heads());
        put_be32(rdb.data() + kLowCylinder, static_cast<u32>(area_end / cylinder));
        put_be32(rdb.data() + kHighCylinder, cylinders - 1);
        put_be32(rdb.data() + kCylinderBlocks, static_cast<u32>(cylinder));

        // The free blocks of the RDB area for the partition blocks.
        std::vector<u64> blocks;
        for (u64 b = rdb_block_ + 1; b < area_end && blocks.size() < layout.entries().size(); ++b) {
            if (used.count(b) == 0) {
                blocks.push_back(b);
            }
        }
        if (blocks.size() < layout.entries().size()) {
            return fail(ErrorCode::invalid_argument, "The blocks of the RDB have no room for the partition blocks");
        }
        std::vector<TableWrite> writes;
        u64 high = rdb_block_;
        for (usize i = 0; i < layout.entries().size(); ++i) {
            const auto& e = layout.entries()[i];
            std::vector<u8> part(512, 0);
            const auto match = std::find_if(old_parts.begin(), old_parts.end(), [&](const u8* b) {
                return be32(b) == kPart && bstr(b + kDriveName, 32) == e.name;
            });
            if (match != old_parts.end()) {
                std::copy_n(*match, 512, part.begin());  // Keep the DOS environment (buffers, mask, boot priority).
            } else {
                put_be32(part.data() + 128, 19);          // de_TableSize.
                put_be32(part.data() + 132, 128);         // de_SizeBlock: 128 longs.
                put_be32(part.data() + 152, 2);           // de_Reserved.
                put_be32(part.data() + 172, 30);          // de_NumBuffers.
                put_be32(part.data() + 180, 0x7FFFFFFF);  // de_MaxTransfer.
                put_be32(part.data() + 184, 0xFFFFFFFF);  // de_Mask.
            }
            put_be32(part.data(), kPart);
            put_be32(part.data() + 12, be32(rdb.data() + 12));  // The host id of the RDB.
            put_be32(part.data() + kNext, i + 1 < blocks.size() ? static_cast<u32>(blocks[i + 1]) : kEnd);
            put_be32(part.data() + kFlags, (be32(part.data() + kFlags) & ~1U) | (e.bootable ? 1U : 0U));
            put_bstr(part.data() + kDriveName, 32, e.name.empty() ? "DH" + std::to_string(i) : e.name);
            put_be32(part.data() + kSurfaces, layout.heads());
            put_be32(part.data() + kSectorsPerBlock, 1);
            put_be32(part.data() + kBlocksPerTrack, layout.track_sectors());
            put_be32(part.data() + kLowCyl, static_cast<u32>(e.first / cylinder));
            put_be32(part.data() + kHighCyl, static_cast<u32>(e.end() / cylinder - 1));
            put_be32(part.data() + kDosType, e.type_code);
            seal(part.data());
            writes.push_back({blocks[i] * 512, std::move(part)});
            high = std::max(high, blocks[i]);
        }
        for (const u64 b : used) {
            high = std::max(high, b);
        }
        put_be32(rdb.data() + kPartitions, blocks.empty() ? kEnd : static_cast<u32>(blocks.front()));
        put_be32(rdb.data() + kHighRdskBlock, static_cast<u32>(high));
        seal(rdb.data());
        writes.insert(writes.begin(), TableWrite{rdb_block_ * 512, std::move(rdb)});
        return writes;
    }

private:
    u64 rdb_block_{0};                      ///< The block of the RDB.
    u64 reserved_blocks_{kReservedBlocks};  ///< The blocks from 0 that the RDB keeps for itself.
};

/// The one scheme object that the reader uses for the names of the types.
const AmigaScheme& rules() {
    static const AmigaScheme kRules;
    return kRules;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_amiga_scheme() {
    return std::make_unique<AmigaScheme>();
}

/// Finds the RDB in the first 16 blocks, then follows the list of partition blocks.
LabelRead read_amiga_label(BlockSource& source, std::span<const u8> head) {
    const u64 total = source_bytes(source);
    std::vector<u8> rdb(head.begin(), head.begin() + 512);
    u64 rdb_block = 0;
    for (; rdb_block < kRdbBlocks; ++rdb_block) {
        if (rdb_block > 0) {
            if ((rdb_block + 1) * 512 > total) {
                return std::optional<PartitionTable>{};
            }
            auto b = detail::read_cached(source, head, rdb_block * 512, 512);
            if (!b.ok()) {
                return b.error();
            }
            rdb = std::move(b).value();
        }
        if (be32(rdb.data()) == kRdsk && block_sum(rdb.data(), be32(rdb.data() + 4)) == 0) {
            break;
        }
    }
    if (rdb_block == kRdbBlocks) {
        return std::optional<PartitionTable>{};
    }
    PartitionTable table;
    table.scheme = PartitionScheme::amiga;
    table.heads = be32(rdb.data() + kRdbHeads);
    table.track_sectors = be32(rdb.data() + kRdbSectors);
    const u64 area_end = std::max<u64>(rdb_block + 1, u64{be32(rdb.data() + kBlocksHigh)} + 1);
    table.label_ranges.emplace_back(rdb_block * 512, 512);
    table.label_ranges.emplace_back((rdb_block + 1) * 512, (area_end - rdb_block - 1) * 512);
    u64 cylinder = u64{table.heads} * table.track_sectors;
    if (cylinder == 0) {
        cylinder = be32(rdb.data() + kCylinderBlocks);
    }
    std::set<u64> seen;
    u32 number = 1;
    for (u64 b = be32(rdb.data() + kPartitions); b != kEnd && seen.insert(b).second && number <= kMaxPartitions;) {
        if ((b + 1) * 512 > total) {
            break;
        }
        auto read = detail::read_cached(source, head, b * 512, 512);
        if (!read.ok()) {
            return read.error();
        }
        const auto& part = read.value();
        if (be32(part.data()) != kPart) {
            break;
        }
        if (block_sum(part.data(), be32(part.data() + 4)) != 0) {
            table.checksum_ok = false;
        }
        // A partition can have a geometry of its own in its DOS environment.
        u64 own = u64{be32(part.data() + kSurfaces)} * be32(part.data() + kBlocksPerTrack) *
                  std::max<u32>(1, be32(part.data() + kSectorsPerBlock));
        own = own != 0 ? own : cylinder;
        const u32 low = be32(part.data() + kLowCyl);
        const u32 high = be32(part.data() + kHighCyl);
        b = be32(part.data() + kNext);
        if (high < low) {
            continue;
        }
        Partition p;
        p.number = number++;
        p.offset = u64{low} * own * 512;
        p.bytes = (u64{high} + 1 - low) * own * 512;
        p.name = bstr(part.data() + kDriveName, 32);
        p.bootable = (be32(part.data() + kFlags) & 1U) != 0;
        p.type_code = be32(part.data() + kDosType);
        LayoutEntry probe;
        probe.type_code = p.type_code;
        p.type = rules().type_text(probe);
        if (const auto* row = rules().find(probe); row != nullptr) {
            p.mbr_type = row->mbr_type;
        }
        add_partition(table, std::move(p), total);
    }
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
