// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The partition table of the NEC PC-9800 series: the IPL in sector 0 (with "IPL1" at byte 4 and AA55h at its end)
/// and 16 entries of 32 bytes in sector 1, little-endian. An entry gives its start and its end as cylinder, head and
/// sector of the geometry of the drive; the table does not keep the geometry. Partitions start and end on whole
/// cylinders. The writer gives the end head and sector, so that a reader can find the geometry again; GNU Parted
/// writes zeros there and uses the geometry of the device.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::fixed_text;
using detail::le16;
using detail::put_fixed_text;
using detail::put_le16;
using detail::source_bytes;

/// The number of entries.
constexpr u32 kEntries = 16;
/// The flag bits: bit 7 of the first system byte (mid) is bootable, bit 7 of the second (sid) is active.
constexpr u32 kBootBit = 0x8000;
constexpr u32 kActiveBit = 0x0080;
/// The boot code of GNU Parted for a disk without an IPL: a far return, then "IPL1".
constexpr u8 kBootCode[] = {0xCB, 0x00, 0x00, 0x00, 'I', 'P', 'L', '1'};

/// The system bytes (mid << 8 | sid, without the flag bits). The first row is the type of a new partition without
/// another type.
constexpr LabelType kTypes[] = {
    {0x2062, "", 0x83, "Linux"},
    {0x2062, "", 0x82, ""},
    {0x2061, "", 0x0C, "FAT32"},
    {0x2061, "", 0x0B, ""},
    {0x2021, "", 0x0E, "FAT16"},
    {0x2021, "", 0x06, ""},
    {0x2011, "", 0x04, "FAT16 (under 32 MiB)"},
    {0x2001, "", 0x01, "FAT12"},
    {0x2031, "", 0x07, "NTFS"},
    {0x2044, "", 0xA5, "BSD (UFS)"},
    {0x0006, "", 0, "N88-BASIC"},
    {0x0404, "", 0, "PC-UX"},
    {0x4000, "", 0, "Minix"},
};

/// Tells if sector 0 has an IPL of a PC-98 table.
bool has_ipl(const u8* sector) noexcept {
    return le16(sector + 510) == 0xAA55 &&
           (std::memcmp(sector + 4, "IPL1", 4) == 0 || std::memcmp(sector + 4, "Linux 98", 8) == 0 ||
            std::memcmp(sector + 4, "GRUB/98 ", 8) == 0);
}

/// The rules of the PC-98 table: 16 entries on whole cylinders, after cylinder 0.
class Pc98Scheme final : public TypedScheme {
public:
    /// Uses the system bytes.
    Pc98Scheme() noexcept : TypedScheme(kTypes, false) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<Pc98Scheme>(*this); }
    /// Gives pc98.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::pc98; }
    /// Gives cylinder 1: cylinder 0 holds the IPL and the table.
    [[nodiscard]] u64 first_usable(const PartitionLayout& layout) const noexcept override {
        return std::max<u64>(2, layout.cylinder_sectors());
    }
    /// Gives 16.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kEntries; }
    /// Gives 16.
    [[nodiscard]] usize max_name_bytes() const noexcept override { return 16; }
    /// Gives true.
    [[nodiscard]] bool uses_cylinders() const noexcept override { return true; }
    /// Gives true.
    [[nodiscard]] bool whole_cylinder_ends() const noexcept override { return true; }
    /// Gives 255: the head is one byte.
    [[nodiscard]] u32 max_heads() const noexcept override { return 255; }
    /// Gives 255: the sector is one byte.
    [[nodiscard]] u32 max_track_sectors() const noexcept override { return 255; }
    /// Gives 65535: the cylinder has 16 bits.
    [[nodiscard]] u64 max_cylinders() const noexcept override { return 0xFFFF; }

    /// Fills the types, and sets the active flag of a new type.
    void fill_type(LayoutEntry& entry) const override {
        TypedScheme::fill_type(entry);
        if ((entry.type_code & (kBootBit | kActiveBit)) == 0) {
            entry.type_code |= kActiveBit;
        }
    }

    /// Gives the sectors 0 and 1. It keeps the IPL of the disk, or puts the boot code of GNU Parted.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        std::vector<u8> sectors(1024, 0);
        const auto old = previous_bytes(options, 0, 512);
        if (!old.empty() && has_ipl(old.data())) {
            std::copy(old.begin(), old.end(), sectors.begin());
        } else {
            std::copy(std::begin(kBootCode), std::end(kBootCode), sectors.begin());
        }
        put_le16(sectors.data() + 510, 0xAA55);
        const u64 heads = layout.heads();
        const u64 track = layout.track_sectors();
        const u64 cylinder = heads * track;
        for (const auto& e : layout.entries()) {
            u8* p = sectors.data() + 512 + (e.number - 1) * 32;
            const u32 code = (e.type_code & ~kBootBit) | (e.bootable ? kBootBit : 0);
            p[0] = static_cast<u8>(code >> 8U);
            p[1] = static_cast<u8>(code);
            const u64 last = e.end() - 1;
            const auto put_chs = [&](u8* at, u64 sector) {
                at[0] = static_cast<u8>(sector % track);
                at[1] = static_cast<u8>(sector % cylinder / track);
                put_le16(at + 2, static_cast<u16>(sector / cylinder));
            };
            put_chs(p + 4, e.first);  // The IPL is at the start of the partition.
            put_chs(p + 8, e.first);
            put_chs(p + 12, last);
            put_fixed_text(p + 16, 16, e.name, ' ');
        }
        return std::vector<TableWrite>{{0, std::move(sectors)}};
    }

protected:
    /// Gives the system bytes without the flag bits.
    [[nodiscard]] u32 type_key(u32 code) const noexcept override { return code & ~(kBootBit | kActiveBit); }
};

/// The one scheme object that the reader uses for the names of the types and the default geometry.
const Pc98Scheme& rules() {
    static const Pc98Scheme kRules;
    return kRules;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_pc98_scheme() {
    return std::make_unique<Pc98Scheme>();
}

/// Checks the IPL, finds the geometry (from an end head and sector, else the geometry of a new table for the disk),
/// then reads the entries.
LabelRead read_pc98_label(BlockSource& source, std::span<const u8> head) {
    const u64 total = source_bytes(source);
    if (!has_ipl(head.data()) || total < 1024) {
        return std::optional<PartitionTable>{};
    }
    auto read = detail::read_cached(source, head, 512, 512);
    if (!read.ok()) {
        return read.error();
    }
    const auto& entries = read.value();
    const auto used = [&](u32 i) {
        const u8* p = entries.data() + i * 32;
        return std::any_of(p, p + 16, [](u8 b) { return b != 0; });
    };
    PartitionTable table;
    table.scheme = PartitionScheme::pc98;
    table.label_ranges.emplace_back(0, 1024);
    for (u32 i = 0; i < kEntries; ++i) {
        const u8* p = entries.data() + i * 32;
        if (used(i) && (p[12] != 0 || p[13] != 0)) {
            table.heads = p[13] + 1U;
            table.track_sectors = p[12] + 1U;
            break;
        }
    }
    if (table.heads == 0) {
        const auto [heads, track] = default_geometry(rules(), total / 512);
        table.heads = heads;
        table.track_sectors = track;
    }
    const u64 track = table.track_sectors;
    const u64 cylinder = u64{table.heads} * track;
    for (u32 i = 0; i < kEntries; ++i) {
        if (!used(i)) {
            continue;
        }
        const u8* p = entries.data() + i * 32;
        const u64 first = le16(p + 10) * cylinder + p[9] * track + p[8];
        const u64 last = p[12] == 0 && p[13] == 0 ? (le16(p + 14) + 1ULL) * cylinder - 1
                                                  : le16(p + 14) * cylinder + p[13] * track + p[12];
        if (last < first) {
            continue;
        }
        Partition part;
        part.number = i + 1;
        part.offset = first * 512;
        part.bytes = (last - first + 1) * 512;
        part.type_code = (u32{p[0]} << 8U) | p[1];
        part.bootable = (p[0] & 0x80U) != 0;
        part.name = fixed_text(p + 16, 16);
        LayoutEntry probe;
        probe.type_code = part.type_code;
        part.type = rules().type_text(probe);
        if (const auto* row = rules().find(probe); row != nullptr) {
            part.mbr_type = row->mbr_type;
        }
        add_partition(table, std::move(part), total);
    }
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
