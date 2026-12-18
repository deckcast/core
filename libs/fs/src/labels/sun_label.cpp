// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The Sun disk label of SPARC systems (<sys/dklabel.h>, VTOC version 1) in sector 0, big-endian. Each of the eight
/// slots has a start cylinder and a number of sectors; slot 3 is the whole disk (tag 5). The label keeps the geometry
/// (heads and sectors of a track) and a XOR checksum of its 16-bit words.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>
#include <cstdio>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::be16;
using detail::be32;
using detail::put_be16;
using detail::put_be32;
using detail::put_fixed_text;
using detail::source_bytes;

/// The magic number at byte 508.
constexpr u16 kMagic = 0xDABE;
/// The sanity number of the VTOC at byte 188.
constexpr u32 kSanity = 0x600DDEEE;
/// The slot of the whole disk (slot 3), and its tag.
constexpr u32 kWholeSlot = 2;
constexpr u8 kWholeTag = 5;
/// The byte offsets of the fields that the writer sets.
constexpr usize kVersion = 128;
constexpr usize kParts = 140;
constexpr usize kInfos = 142;
constexpr usize kSanityAt = 188;
constexpr usize kSpeed = 420;
constexpr usize kPhysCyl = 422;
constexpr usize kInterleave = 430;
constexpr usize kDataCyl = 432;
constexpr usize kAltCyl = 434;
constexpr usize kHeads = 436;
constexpr usize kTrack = 438;
constexpr usize kTable = 444;
constexpr usize kMagicAt = 508;
constexpr usize kChecksum = 510;

/// The tags of the label. The first row is the type of a new partition without another type.
constexpr LabelType kTypes[] = {
    {0x83, "", 0x83, "Linux"},      {0x82, "", 0x82, "Linux swap"}, {0x8E, "", 0x8E, "Linux LVM"},
    {0xFD, "", 0xFD, "Linux RAID"}, {0x02, "", 0xBF, "root"},       {0x01, "", 0xBE, "boot"},
    {0x03, "", 0, "swap"},          {0x04, "", 0, "usr"},           {0x06, "", 0, "stand"},
    {0x07, "", 0, "var"},           {0x08, "", 0, "home"},          {0x09, "", 0, "alternates"},
};

/// Gives the XOR of the big-endian 16-bit words before the checksum field.
u16 checksum(const u8* label) noexcept {
    u16 sum = 0;
    for (usize i = 0; i < kChecksum; i += 2) {
        sum ^= be16(label + i);
    }
    return sum;
}

/// The rules of the Sun label: eight slots that start on cylinders, slot 3 for the whole disk.
class SunScheme final : public TypedScheme {
public:
    /// Uses the tags of the label.
    SunScheme() noexcept : TypedScheme(kTypes, false) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<SunScheme>(*this); }
    /// Gives sun.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::sun; }
    /// Gives sector 0: a partition can start at cylinder 0, as the label fits in the boot block of UFS.
    [[nodiscard]] u64 first_usable(const PartitionLayout& /*layout*/) const noexcept override { return 0; }
    /// Gives 7: eight slots, one for the whole disk.
    [[nodiscard]] u32 max_partitions() const noexcept override { return 7; }
    /// Gives 8.
    [[nodiscard]] u32 max_number() const noexcept override { return 8; }
    /// Keeps slot 3 for the whole disk.
    [[nodiscard]] bool reserved_number(u32 number) const noexcept override { return number == kWholeSlot + 1; }
    /// Gives true: each slot starts on a cylinder.
    [[nodiscard]] bool uses_cylinders() const noexcept override { return true; }
    /// Gives 65535: the label keeps 16 bits.
    [[nodiscard]] u32 max_heads() const noexcept override { return 0xFFFF; }
    /// Gives 65535: the label keeps 16 bits.
    [[nodiscard]] u32 max_track_sectors() const noexcept override { return 0xFFFF; }
    /// Gives 65535: the label keeps 16 bits.
    [[nodiscard]] u64 max_cylinders() const noexcept override { return 0xFFFF; }

    /// Gives sector 0. It keeps the text, the volume name and the other fields of the label before the write.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        std::vector<u8> label(512, 0);
        const auto old = previous_bytes(options, 0, 512);
        const u64 cylinder = layout.cylinder_sectors();
        const u64 cylinders = std::min<u64>(layout.disk_sectors() / cylinder, max_cylinders());
        if (!old.empty() && be16(old.data() + kMagicAt) == kMagic) {
            std::copy(old.begin(), old.end(), label.begin());
        } else {
            std::array<char, 128> info{};
            std::snprintf(info.data(), info.size(), "DeckCast cyl %u alt 0 hd %u sec %u",
                          static_cast<unsigned>(cylinders), layout.heads(), layout.track_sectors());
            put_fixed_text(label.data(), 128, info.data());
            put_be32(label.data() + kVersion, 1);
            put_be32(label.data() + kSanityAt, kSanity);
            put_be16(label.data() + kSpeed, 5400);
            put_be16(label.data() + kInterleave, 1);
        }
        put_be16(label.data() + kParts, 8);
        put_be16(label.data() + kPhysCyl, static_cast<u16>(cylinders));
        put_be16(label.data() + kDataCyl, static_cast<u16>(cylinders));
        put_be16(label.data() + kAltCyl, 0);
        put_be16(label.data() + kHeads, static_cast<u16>(layout.heads()));
        put_be16(label.data() + kTrack, static_cast<u16>(layout.track_sectors()));
        std::fill_n(label.begin() + kInfos, 32, u8{0});
        std::fill_n(label.begin() + kTable, 64, u8{0});
        label[kInfos + kWholeSlot * 4 + 1] = kWholeTag;
        put_be32(label.data() + kTable + kWholeSlot * 8 + 4, static_cast<u32>(cylinders * cylinder));
        for (const auto& e : layout.entries()) {
            const usize slot = e.number - 1;
            label[kInfos + slot * 4 + 1] = static_cast<u8>(e.type_code);
            put_be32(label.data() + kTable + slot * 8, static_cast<u32>(e.first / cylinder));
            put_be32(label.data() + kTable + slot * 8 + 4, static_cast<u32>(e.sectors));
        }
        put_be16(label.data() + kMagicAt, kMagic);
        put_be16(label.data() + kChecksum, checksum(label.data()));
        return std::vector<TableWrite>{{0, std::move(label)}};
    }
};

/// The one scheme object that the reader uses for the names of the types.
const SunScheme& rules() {
    static const SunScheme kRules;
    return kRules;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_sun_scheme() {
    return std::make_unique<SunScheme>();
}

/// Checks the magic number and the checksum (or the VTOC sanity number), then reads the slots with the geometry of
/// the label. The whole disk slot and the empty slots are left out.
LabelRead read_sun_label(BlockSource& source, std::span<const u8> head) {
    const u8* label = head.data();
    if (be16(label + kMagicAt) != kMagic) {
        return std::optional<PartitionTable>{};
    }
    const bool checksum_ok = (checksum(label) ^ be16(label + kChecksum)) == 0;
    if (!checksum_ok && be32(label + kSanityAt) != kSanity) {
        return std::optional<PartitionTable>{};
    }
    PartitionTable table;
    table.scheme = PartitionScheme::sun;
    table.checksum_ok = checksum_ok;
    table.heads = be16(label + kHeads);
    table.track_sectors = be16(label + kTrack);
    table.label_ranges.emplace_back(0, 512);
    const u64 cylinder = u64{table.heads} * table.track_sectors;
    const u64 total = source_bytes(source);
    for (u32 i = 0; i < 8; ++i) {
        const u8 tag = label[kInfos + i * 4 + 1];
        const u32 sectors = be32(label + kTable + i * 8 + 4);
        if (sectors == 0 || tag == 0 || tag == kWholeTag) {
            continue;
        }
        Partition p;
        p.number = i + 1;
        p.offset = u64{be32(label + kTable + i * 8)} * cylinder * 512;
        p.bytes = u64{sectors} * 512;
        p.type_code = tag;
        LayoutEntry probe;
        probe.type_code = tag;
        p.type = rules().type_text(probe);
        if (const auto* row = rules().find(probe); row != nullptr) {
            p.mbr_type = row->mbr_type;
        }
        add_partition(table, std::move(p), total);
    }
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
