// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The BSD disk label (<sys/disklabel.h>) on a whole disk. GNU Parted and the Alpha put the label at byte 64 of
/// sector 0, after a boot block, and keep a checksum of the boot block in its last eight bytes. The i386 systems put
/// the label at the start of sector 1. The reader finds both; the writer keeps the place that the disk had, and uses
/// the place of GNU Parted for a new label.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::le16;
using detail::le32;
using detail::le64;
using detail::put_le16;
using detail::put_le32;
using detail::put_le64;
using detail::source_bytes;

/// The magic number of the label, in d_magic and d_magic2.
constexpr u32 kMagic = 0x82564557;
/// The most partitions that the writer gives (NetBSD has 16; FreeBSD and GNU Parted 8).
constexpr u32 kMaxPartitions = 16;
/// The bytes of the label before the partitions.
constexpr usize kHeadBytes = 148;

/// The file system types of the label. The first row is the type of a new partition without another type.
constexpr LabelType kTypes[] = {
    {10, "", 0, "other"},    {7, "", 0xA5, "4.2BSD"}, {1, "", 0x82, "swap"},    {8, "", 0x0C, "MSDOS"},
    {8, "", 0x0B, ""},       {8, "", 0x0E, ""},       {8, "", 0x06, ""},        {8, "", 0x04, ""},
    {8, "", 0x01, ""},       {8, "", 0x07, ""},       {17, "", 0x83, "ext2fs"}, {15, "", 0xFD, "RAID"},
    {14, "", 0x8E, "vinum"}, {2, "", 0, "V6"},        {3, "", 0, "V7"},         {4, "", 0, "SysV"},
    {5, "", 0, "v71K"},      {6, "", 0, "V8"},        {9, "", 0, "4.4LFS"},     {11, "", 0, "HPFS"},
    {12, "", 0, "ISO9660"},  {13, "", 0, "boot"},     {18, "", 0, "NTFS"},      {27, "", 0, "ZFS"},
};

/// Gives the XOR of the little-endian 16-bit words of a range.
u16 xor_words(const u8* p, usize words) noexcept {
    u16 sum = 0;
    for (usize i = 0; i < words; ++i) {
        sum ^= le16(p + i * 2);
    }
    return sum;
}

/// Tells if a label at p has the magic number twice.
bool has_label(const u8* p) noexcept {
    return le32(p) == kMagic && le32(p + 132) == kMagic;
}

/// The rules of the BSD disk label: up to 16 slots ('a' to 'p') with 32-bit sector numbers.
class BsdScheme final : public TypedScheme {
public:
    /// Uses the file system types of the label.
    BsdScheme() noexcept : TypedScheme(kTypes, false) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<BsdScheme>(*this); }
    /// Gives bsd.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::bsd; }
    /// Gives 16.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kMaxPartitions; }
    /// Gives sector 2 for a label in sector 1, else sector 1.
    [[nodiscard]] u64 first_usable(const PartitionLayout& /*layout*/) const noexcept override {
        return label_sector_ + 1;
    }

    /// Keeps the sector of the label that the disk has.
    void adopt(const PartitionTable& table) override {
        label_sector_ = !table.label_ranges.empty() && table.label_ranges.front().first == 512 ? 1 : 0;
    }

    /// Gives the sector of the label. It keeps the other fields and the boot code of the label before the write.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        const usize at = label_sector_ == 0 ? 64 : 0;
        std::vector<u8> sector(512, 0);
        const auto old = previous_bytes(options, u64{label_sector_} * 512, 512);
        const bool keep = !old.empty() && has_label(old.data() + at);
        u8* label = sector.data() + at;
        if (keep) {
            std::copy(old.begin(), old.end(), sector.begin());
        } else {
            const u64 disk = std::min<u64>(layout.disk_sectors(), 0xFFFFFFFFULL);
            constexpr u32 kHeads = 4;
            constexpr u32 kTrack = 32;
            put_le32(label, kMagic);
            put_le16(label + 4, 4);  // d_type: SCSI.
            put_le32(label + 40, 512);
            put_le32(label + 44, kTrack);
            put_le32(label + 48, kHeads);
            put_le32(label + 52, static_cast<u32>(disk / (kHeads * kTrack)));
            put_le32(label + 56, kHeads * kTrack);
            put_le32(label + 60, static_cast<u32>(disk));
            put_le16(label + 72, 3600);  // d_rpm.
            put_le16(label + 74, 1);     // d_interleave.
            put_le32(label + 132, kMagic);
            put_le32(label + 140, 8192);  // d_bbsize.
            put_le32(label + 144, 8192);  // d_sbsize.
        }
        u32 count = keep ? std::min<u32>(le16(label + 138), kMaxPartitions) : 0;
        count = std::max<u32>(count, 8);
        std::fill_n(label + kHeadBytes, kMaxPartitions * 16, u8{0});
        for (const auto& e : layout.entries()) {
            u8* p = label + kHeadBytes + (e.number - 1) * 16;
            put_le32(p, static_cast<u32>(e.sectors));
            put_le32(p + 4, static_cast<u32>(e.first));
            p[12] = static_cast<u8>(e.type_code);
            count = std::max(count, e.number);
        }
        put_le16(label + 138, static_cast<u16>(count));
        put_le16(label + 136, 0);
        put_le16(label + 136, xor_words(label, kHeadBytes / 2 + 8 * count));
        if (label_sector_ == 0) {
            // The boot block checksum of the Alpha SRM console: the sum of the first 63 64-bit words.
            u64 sum = 0;
            for (usize i = 0; i < 63; ++i) {
                sum += le64(sector.data() + i * 8);
            }
            put_le64(sector.data() + 504, sum);
        }
        return std::vector<TableWrite>{{u64{label_sector_} * 512, std::move(sector)}};
    }

private:
    u32 label_sector_{0};  ///< The sector of the label: 0 (at byte 64) or 1 (at byte 0).
};

/// The one scheme object that the reader uses for the names of the types.
const BsdScheme& rules() {
    static const BsdScheme kRules;
    return kRules;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_bsd_scheme() {
    return std::make_unique<BsdScheme>();
}

/// Finds the label at byte 64 of sector 0, else at the start of sector 1, then reads its partitions.
LabelRead read_bsd_label(BlockSource& source, std::span<const u8> head) {
    const u64 total = source_bytes(source);
    std::vector<u8> sector(head.begin(), head.begin() + 512);
    usize at = 64;
    u64 label_offset = 0;
    if (!has_label(sector.data() + at)) {
        if (total < 1024) {
            return std::optional<PartitionTable>{};
        }
        auto s1 = detail::read_cached(source, head, 512, 512);
        if (!s1.ok()) {
            return s1.error();
        }
        sector = std::move(s1).value();
        at = 0;
        label_offset = 512;
        if (!has_label(sector.data())) {
            return std::optional<PartitionTable>{};
        }
    }
    const u8* label = sector.data() + at;
    const usize room = (512 - at - kHeadBytes) / 16;
    const usize count = std::min<usize>(le16(label + 138), room);
    PartitionTable table;
    table.scheme = PartitionScheme::bsd;
    table.label_ranges.emplace_back(label_offset, 512);
    // BSD covers the label up to the end of the partitions; GNU Parted covers 15 words fewer.
    table.checksum_ok = xor_words(label, kHeadBytes / 2 + 8 * count) == 0 || [&] {
        std::vector<u8> copy(label, label + kHeadBytes + count * 16);
        const u16 stored = le16(copy.data() + 136);
        put_le16(copy.data() + 136, 0);
        return xor_words(copy.data(), 59 + count) == stored;
    }();
    for (usize i = 0; i < count; ++i) {
        const u8* p = label + kHeadBytes + i * 16;
        const u32 size = le32(p);
        const u8 fstype = p[12];
        if (size == 0 || fstype == 0) {
            continue;  // An unused slot, or the raw slot 'c' of the whole disk.
        }
        Partition part;
        part.number = static_cast<u32>(i + 1);
        part.offset = u64{le32(p + 4)} * 512;
        part.bytes = u64{size} * 512;
        part.type_code = fstype;
        LayoutEntry probe;
        probe.type_code = fstype;
        part.type = rules().type_text(probe);
        if (const auto* row = rules().find(probe); row != nullptr) {
            part.mbr_type = row->mbr_type;
        }
        add_partition(table, std::move(part), total);
    }
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
