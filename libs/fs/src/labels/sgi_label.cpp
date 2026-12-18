// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The SGI disk volume header (<sys/dvh.h>) in sector 0, big-endian: the device parameters, a volume directory of
/// boot files, and 16 partition slots. Slot 9 is the volume header itself (type 0), which holds the boot files; slot
/// 11 is the whole volume (type 6). The 32-bit words of the header add up to 0.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::be32;
using detail::put_be16;
using detail::put_be32;
using detail::source_bytes;

/// The magic number at byte 0.
constexpr u32 kMagic = 0x0BE5A941;
/// The byte offsets of the device parameters that the writer sets, of the partition slots and of the checksum.
constexpr usize kCylinders = 28;
constexpr usize kHeads = 32;
constexpr usize kTrack = 38;
constexpr usize kSectorBytes = 40;
constexpr usize kTable = 312;
constexpr usize kChecksum = 504;
/// The slots of the volume header and of the whole volume, and their types.
constexpr u32 kHeaderSlot = 8;
constexpr u32 kVolumeSlot = 10;
constexpr u32 kVolumeType = 6;
/// The sectors of a new volume header, as GNU Parted makes it (2 MiB).
constexpr u64 kHeaderSectors = 4096;

/// The partition types of the header. The first row is the type of a new partition without another type. Type 0
/// (the volume header) is not here: a type of 0 means no type in a LayoutEntry.
constexpr LabelType kTypes[] = {
    {0x83, "", 0x83, "Linux"},
    {0x82, "", 0x82, "Linux swap"},
    {0x8E, "", 0x8E, "Linux LVM"},
    {0xFD, "", 0xFD, "Linux RAID"},
    {10, "", 0, "XFS"},
    {11, "", 0, "XFS log"},
    {3, "", 0, "raw"},
    {4, "", 0xA5, "BSD"},
    {5, "", 0, "SysV"},
    {7, "", 0, "EFS"},
    {12, "", 0, "XLV"},
    {13, "", 0, "XVM"},
};

/// Gives the sum of the big-endian 32-bit words of the header.
u32 word_sum(const u8* header) noexcept {
    u32 sum = 0;
    for (usize i = 0; i < 512; i += 4) {
        sum += be32(header + i);
    }
    return sum;
}

/// The rules of the SGI volume header: 16 slots, two of them for the label.
class SgiScheme final : public TypedScheme {
public:
    /// Uses the types of the header.
    SgiScheme() noexcept : TypedScheme(kTypes, false) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<SgiScheme>(*this); }
    /// Gives sgi.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::sgi; }
    /// Gives the sector after the volume header partition.
    [[nodiscard]] u64 first_usable(const PartitionLayout& /*layout*/) const noexcept override {
        return std::max<u64>(1, header_first_ + header_sectors_);
    }
    /// Gives 14: 16 slots, two for the label.
    [[nodiscard]] u32 max_partitions() const noexcept override { return 14; }
    /// Gives 16.
    [[nodiscard]] u32 max_number() const noexcept override { return 16; }
    /// Keeps slot 9 (the volume header) and slot 11 (the whole volume).
    [[nodiscard]] bool reserved_number(u32 number) const noexcept override {
        return number == kHeaderSlot + 1 || number == kVolumeSlot + 1;
    }

    /// Keeps the place of the volume header partition, or no volume header when the disk has none.
    void adopt(const PartitionTable& table) override {
        header_first_ = 0;
        header_sectors_ = 0;
        for (const auto& p : table.partitions) {
            if (p.reserved && p.number == kHeaderSlot + 1 && p.offset == 0) {
                header_sectors_ = p.bytes / 512;
            }
        }
    }

    /// Gives sector 0. It keeps the boot file, the root and swap slots, the device parameters and the volume directory
    /// of the header before the write.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        std::vector<u8> header(512, 0);
        const auto old = previous_bytes(options, 0, 512);
        if (!old.empty() && be32(old.data()) == kMagic) {
            std::copy(old.begin(), old.end(), header.begin());
        } else {
            put_be32(header.data(), kMagic);
            put_be16(header.data() + 4, 0xFFFF);  // No root slot, as GNU Parted writes.
            put_be16(header.data() + 6, 0xFFFF);  // No swap slot.
            constexpr u32 kGeometryHeads = 4;
            constexpr u32 kGeometryTrack = 32;
            put_be16(
                header.data() + kCylinders,
                static_cast<u16>(std::min<u64>(layout.disk_sectors() / (kGeometryHeads * kGeometryTrack), 0xFFFF)));
            put_be16(header.data() + kHeads, kGeometryHeads);
            put_be16(header.data() + kTrack, kGeometryTrack);
            put_be16(header.data() + kSectorBytes, 512);
        }
        std::fill_n(header.begin() + kTable, 16 * 12, u8{0});
        const auto put_slot = [&](u32 slot, u64 first, u64 sectors, u32 type) {
            u8* p = header.data() + kTable + slot * 12;
            put_be32(p, static_cast<u32>(sectors));
            put_be32(p + 4, static_cast<u32>(first));
            put_be32(p + 8, type);
        };
        if (header_sectors_ != 0) {
            put_slot(kHeaderSlot, header_first_, header_sectors_, 0);
        }
        put_slot(kVolumeSlot, 0, std::min<u64>(layout.disk_sectors(), 0xFFFFFFFFULL), kVolumeType);
        for (const auto& e : layout.entries()) {
            put_slot(e.number - 1, e.first, e.sectors, e.type_code);
        }
        put_be32(header.data() + kChecksum, 0);
        put_be32(header.data() + kChecksum, 0U - word_sum(header.data()));
        return std::vector<TableWrite>{{0, std::move(header)}};
    }

private:
    u64 header_first_{0};                 ///< The first sector of the volume header partition.
    u64 header_sectors_{kHeaderSectors};  ///< The sectors of the volume header partition, or 0 for none.
};

/// The one scheme object that the reader uses for the names of the types.
const SgiScheme& rules() {
    static const SgiScheme kRules;
    return kRules;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_sgi_scheme() {
    return std::make_unique<SgiScheme>();
}

/// Checks the magic number, then reads the slots. The volume header slot is a reserved partition; the whole volume
/// slot is left out.
LabelRead read_sgi_label(BlockSource& source, std::span<const u8> head) {
    const u8* header = head.data();
    if (be32(header) != kMagic) {
        return std::optional<PartitionTable>{};
    }
    PartitionTable table;
    table.scheme = PartitionScheme::sgi;
    table.checksum_ok = word_sum(header) == 0;
    table.label_ranges.emplace_back(0, 512);
    const u64 total = source_bytes(source);
    for (u32 i = 0; i < 16; ++i) {
        const u8* slot = header + kTable + i * 12;
        const u32 sectors = be32(slot);
        const u32 type = be32(slot + 8);
        if (sectors == 0 || type == kVolumeType) {
            continue;
        }
        Partition p;
        p.number = i + 1;
        p.offset = u64{be32(slot + 4)} * 512;
        p.bytes = u64{sectors} * 512;
        p.type_code = type;
        if (type == 0) {
            p.reserved = true;
            p.type = "Volume header";
        } else {
            LayoutEntry probe;
            probe.type_code = type;
            p.type = rules().type_text(probe);
            if (const auto* row = rules().find(probe); row != nullptr) {
                p.mbr_type = row->mbr_type;
            }
        }
        add_partition(table, std::move(p), total);
    }
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
