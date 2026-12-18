// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The Apple partition map ("Inside Macintosh: Devices", the SCSI Manager chapter). Block 0 is the driver
/// descriptor map ('ER'). Blocks 1 to 63 hold the map entries ('PM'): entry 1 is the map itself
/// ("Apple_partition_map"), and the gaps between partitions are "Apple_Free" entries. GNU Parted writes the same
/// layout.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>
#include <cstring>
#include <set>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::be16;
using detail::be32;
using detail::fixed_text;
using detail::put_be16;
using detail::put_be32;
using detail::put_fixed_text;
using detail::source_bytes;

/// The largest number of map entries that the reader reads.
constexpr u32 kMaxEntries = 256;
/// The blocks of the map that a new table has (blocks 1 to 63).
constexpr u32 kMapBlocks = 63;
/// The status bit of a bootable partition.
constexpr u32 kStatusBootable = 0x08;

/// The types of the Apple partition map. The first row is the type of a new partition without another type.
constexpr LabelType kTypes[] = {
    {0, "Apple_UNIX_SVR2", 0x83, "Apple_UNIX_SVR2"},
    {0, "Apple_UNIX_SVR2", 0x82, ""},
    {0, "Apple_HFS", 0xAF, "Apple_HFS"},
    {0, "Apple_HFSX", 0xAF, "Apple_HFSX"},
    {0, "Apple_Boot", 0xAB, "Apple_Boot"},
    {0, "Apple_UFS", 0xA8, "Apple_UFS"},
    {0, "Apple_Bootstrap", 0, "Apple_Bootstrap"},
    {0, "DOS_FAT_32", 0x0C, "DOS_FAT_32"},
    {0, "DOS_FAT_32", 0x0B, ""},
    {0, "DOS_FAT_16", 0x0E, "DOS_FAT_16"},
    {0, "DOS_FAT_16", 0x06, ""},
    {0, "DOS_FAT_16", 0x04, ""},
    {0, "DOS_FAT_12", 0x01, "DOS_FAT_12"},
    {0, "Windows_NTFS", 0x07, "Windows_NTFS"},
    {0, "Linux_LVM", 0x8E, "Linux_LVM"},
    {0, "Linux_RAID", 0xFD, "Linux_RAID"},
    {0, "Apple_Driver43", 0, "Apple_Driver43"},
    {0, "Apple_Driver_ATA", 0, "Apple_Driver_ATA"},
    {0, "Apple_Patches", 0, "Apple_Patches"},
    {0, "Apple_partition_map", 0, "Apple_partition_map"},
};

/// The rules of the Apple partition map: the map in blocks 1 to 63, names of 31 bytes and type texts.
class AppleScheme final : public TypedScheme {
public:
    /// Uses the type texts of the map.
    AppleScheme() noexcept : TypedScheme(kTypes, true) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<AppleScheme>(*this); }
    /// Gives apple.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::apple; }
    /// Allows blocks of 512, 1024, 2048 and 4096 bytes.
    [[nodiscard]] bool allows_sector_size(u32 sb) const noexcept override {
        return sb == 512 || sb == 1024 || sb == 2048 || sb == 4096;
    }
    /// Gives block 64, after the map.
    [[nodiscard]] u64 first_usable(const PartitionLayout& /*layout*/) const noexcept override { return 1 + kMapBlocks; }
    /// Gives 62: the map has 63 entries, and the first is the map.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kMapBlocks - 1; }
    /// Gives 63.
    [[nodiscard]] u32 max_number() const noexcept override { return kMapBlocks; }
    /// Keeps entry 1 for the map.
    [[nodiscard]] bool reserved_number(u32 number) const noexcept override { return number == 1; }
    /// Gives 31: the name field has 32 bytes with a zero at the end.
    [[nodiscard]] usize max_name_bytes() const noexcept override { return 31; }

    /// Gives block 0 and the map. The entries keep the boot fields of the entries before the write when the start,
    /// the size and the type agree (for example a driver partition).
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        const u32 sb = layout.sector_bytes();
        const u32 blocks = static_cast<u32>(std::min<u64>(layout.disk_sectors(), 0xFFFFFFFFULL));
        std::vector<u8> block0(sb, 0);
        if (const auto old = previous_bytes(options, 0, 512); !old.empty() && be16(old.data()) == 0x4552) {
            std::copy(old.begin(), old.end(), block0.begin());  // Keep the driver list.
        }
        put_be16(block0.data(), 0x4552);
        put_be16(block0.data() + 2, static_cast<u16>(sb));
        put_be32(block0.data() + 4, blocks);

        // The entries by their place in the map: the map, the partitions, then the free ranges.
        struct Slot {
            u32 start{0};
            u32 count{0};
            std::string name;
            std::string type;
            u32 status{0};
        };
        std::vector<std::optional<Slot>> slots(kMapBlocks + 1);
        slots[1] = Slot{1, kMapBlocks, "Apple", "Apple_partition_map", 0x37};
        for (const auto& e : layout.entries()) {
            const bool hfs = e.type_id == "Apple_HFS" || e.type_id == "Apple_HFSX";
            slots[e.number] = Slot{static_cast<u32>(e.first), static_cast<u32>(e.sectors), e.name, e.type_id,
                                   (hfs ? 0x7FU : 0x33U) | (e.bootable ? kStatusBootable : 0U)};
        }
        u64 cursor = first_usable(layout);
        const auto add_free = [&](u64 from, u64 to) {
            if (to <= from) {
                return;
            }
            const auto it = std::find_if(slots.begin() + 2, slots.end(), [](const auto& s) { return !s; });
            if (it != slots.end()) {
                *it = Slot{static_cast<u32>(from), static_cast<u32>(to - from), "Extra", "Apple_Free", 0};
            }
        };
        for (const auto& e : layout.entries()) {
            add_free(cursor, e.first);
            cursor = std::max(cursor, e.end());
        }
        add_free(cursor, blocks);
        u32 count = 0;
        for (u32 i = 1; i <= kMapBlocks; ++i) {
            count = slots[i] ? i : count;
        }

        std::vector<u8> map(static_cast<usize>(kMapBlocks) * sb, 0);
        for (u32 i = 1; i <= count; ++i) {
            u8* p = map.data() + static_cast<usize>(i - 1) * sb;
            const auto& slot = slots[i];
            if (slot) {
                const auto old = previous_bytes(options, u64{i} * sb, 512);
                if (!old.empty() && be16(old.data()) == 0x504D && be32(old.data() + 8) == slot->start &&
                    be32(old.data() + 12) == slot->count && fixed_text(old.data() + 48, 32) == slot->type) {
                    std::copy(old.begin(), old.end(), p);  // Keep the boot fields and the processor.
                } else {
                    put_be32(p + 84, slot->count);  // The data area is all of the partition.
                    put_be32(p + 88, slot->status);
                }
                put_fixed_text(p + 16, 32, slot->name.substr(0, 31));
                put_fixed_text(p + 48, 32, slot->type.substr(0, 31));
                put_be32(p + 8, slot->start);
                put_be32(p + 12, slot->count);
            } else {
                put_fixed_text(p + 48, 32, "Apple_Void");
            }
            put_be16(p, 0x504D);
            put_be32(p + 4, count);
        }
        std::vector<TableWrite> writes;
        writes.push_back({0, std::move(block0)});
        writes.push_back({u64{sb}, std::move(map)});
        return writes;
    }
};

/// The one scheme object that the reader uses for the names of the types.
const AppleScheme& rules() {
    static const AppleScheme kRules;
    return kRules;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_apple_scheme() {
    return std::make_unique<AppleScheme>();
}

/// Reads the block size from the driver descriptor map, then the map entries from block 1.
LabelRead read_apple_label(BlockSource& source, std::span<const u8> head) {
    if (head[0] != 'E' || head[1] != 'R') {
        return std::optional<PartitionTable>{};
    }
    u32 block = be16(head.data() + 2);
    if (block != 512 && block != 1024 && block != 2048 && block != 4096) {
        block = 512;
    }
    const u64 total = source_bytes(source);
    PartitionTable table;
    table.scheme = PartitionScheme::apple;
    table.sector_bytes = block;
    table.label_ranges.emplace_back(0, block);
    u32 entries = 1;
    for (u32 i = 1; i <= entries && i <= kMaxEntries; ++i) {
        if (static_cast<u64>(i) * block + 512 > total) {
            break;
        }
        auto e = detail::read_cached(source, head, static_cast<u64>(i) * block, 512);
        if (!e.ok()) {
            return e.error();
        }
        const auto& b = e.value();
        if (be16(b.data()) != 0x504D) {
            break;
        }
        entries = be32(b.data() + 4);
        Partition p;
        p.number = i;
        p.offset = static_cast<u64>(be32(b.data() + 8)) * block;
        p.bytes = static_cast<u64>(be32(b.data() + 12)) * block;
        p.name = fixed_text(b.data() + 16, 32);
        p.type_id = fixed_text(b.data() + 48, 32);
        p.type = p.type_id;
        p.bootable = (be32(b.data() + 88) & kStatusBootable) != 0;
        if (p.type_id == "Apple_Free" || p.type_id == "Apple_Void") {
            continue;
        }
        p.reserved = p.type_id == "Apple_partition_map";
        LayoutEntry probe;
        probe.type_id = p.type_id;
        if (const auto* row = rules().find(probe); row != nullptr) {
            p.mbr_type = row->mbr_type;
        }
        add_partition(table, std::move(p), total);
    }
    if (table.partitions.empty()) {
        return std::optional<PartitionTable>{};
    }
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
