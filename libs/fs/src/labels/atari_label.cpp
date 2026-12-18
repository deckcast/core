// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The Atari AHDI root sector, big-endian: four primary entries, eight more ICD entries, the size of the disk and the
/// bad sector list (BSL). An "XGM" entry is an extended partition: a chain of extended root sectors (ARS), one before
/// each logical partition, as the extended boot records of an MBR. Each entry has a three-letter id, for example
/// "BGM" (FAT16) or "LNX". The sector has no magic number, so the reader checks it as strictly as GNU Parted does.
/// The 16-bit words of a bootable root sector add up to 1234h.

#include "../le_bytes.hpp"
#include "../partition_io.hpp"
#include "../table_scheme.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

namespace dc::fs {

namespace {

using detail::add_partition;
using detail::be16;
using detail::be32;
using detail::put_be16;
using detail::put_be32;
using detail::read_at;
using detail::source_bytes;

/// The byte offsets of the root sector.
constexpr usize kIcd = 0x156;
constexpr usize kDiskSize = 0x1C2;
constexpr usize kAhdi = 0x1C6;
constexpr usize kBslStart = 0x1F6;
constexpr usize kBslCount = 0x1FA;
constexpr usize kChecksum = 0x1FE;
/// The flag bits of an entry.
constexpr u8 kUsed = 0x01;
constexpr u8 kBoot = 0x80;
/// The checksums of a bootable and of a plain root sector.
constexpr u16 kBootSum = 0x1234;
constexpr u16 kPlainSum = 0x4321;
/// The most sectors of an Atari disk.
constexpr u64 kMaxSectors = 0x7FFFFFFF;
/// The most partitions that the reader follows (as GNU Parted).
constexpr u32 kMaxParts = 64;
/// The text that GNU Parted puts in the four entries of an empty table.
constexpr char kEmptySignature[] = "PARTEDATARI";
/// The ids that an ICD entry can have.
constexpr std::string_view kIcdIds[] = {"BGM", "GEM", "LNX", "SWP", "RAW"};

/// The ids of the entries. The first row is the type of a new partition without another type.
constexpr LabelType kTypes[] = {
    {0, "RAW", 0x07, "RAW"},
    {0, "BGM", 0x06, "BGM (FAT16)"},
    {0, "BGM", 0x0E, ""},
    {0, "GEM", 0x04, "GEM (FAT16, under 32 MiB)"},
    {0, "F32", 0x0C, "F32 (FAT32)"},
    {0, "F32", 0x0B, ""},
    {0, "LNX", 0x83, "LNX (Linux)"},
    {0, "SWP", 0x82, "SWP (Linux swap)"},
    {0, "MAC", 0xAF, "MAC (HFS)"},
    {0, "UNX", 0, "UNX (System V)"},
    {0, "MIX", 0, "MIX (Minix)"},
};

/// One entry of a root sector.
struct RawEntry {
    u8 flag{0};
    std::string id;
    u32 start{0};
    u32 size{0};
};

/// Reads an entry.
RawEntry entry_at(const u8* p) {
    return RawEntry{p[0], std::string(reinterpret_cast<const char*>(p + 1), 3), be32(p + 4), be32(p + 8)};
}

/// Writes an entry.
void put_entry(u8* p, u8 flag, std::string_view id, u64 start, u64 size) {
    p[0] = flag;
    for (usize i = 0; i < 3; ++i) {
        p[1 + i] = i < id.size() ? static_cast<u8>(id[i]) : u8{' '};
    }
    put_be32(p + 4, static_cast<u32>(start));
    put_be32(p + 8, static_cast<u32>(size));
}

/// Tells if a range lies in a disk of disk sectors, as GNU Parted checks it.
bool range_ok(u32 start, u32 size, u32 disk) noexcept {
    const u64 end = u64{start} + size;
    return start > 0 && start <= disk && size > 0 && size <= disk && end <= disk;
}

/// Tells if an entry has a used flag, an id of three letters or digits and a range in the disk.
bool entry_valid(const RawEntry& e, u32 disk) {
    return (e.flag & kUsed) != 0 &&
           std::all_of(e.id.begin(), e.id.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)); }) &&
           range_ok(e.start, e.size, disk);
}

/// Gives the sum of the 16-bit words of a sector.
u16 word_sum(const u8* sector) noexcept {
    u16 sum = 0;
    for (usize i = 0; i < 512; i += 2) {
        sum = static_cast<u16>(sum + be16(sector + i));
    }
    return sum;
}

/// Sets the checksum of a sector: 1234h for a bootable sector, else a value that is not 1234h and not 55AAh.
void seal(u8* sector, bool boot) {
    put_be16(sector + kChecksum, 0);
    const u16 sum = word_sum(sector);
    const auto boot_value = static_cast<u16>(kBootSum - sum);
    if (boot) {
        put_be16(sector + kChecksum, boot_value);
        return;
    }
    auto value = static_cast<u16>(kPlainSum - sum);
    while (value == 0x55AA || value == boot_value) {
        ++value;
    }
    put_be16(sector + kChecksum, value);
}

/// The rules of the Atari table: four primary slots, eight ICD slots, and logical partitions behind XGM.
class AtariScheme final : public Typed<ExtendedScheme> {
public:
    /// Uses the ids of the entries.
    AtariScheme() noexcept : Typed<ExtendedScheme>(kTypes, true) {}

    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<AtariScheme>(*this); }
    /// Gives atari.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::atari; }
    /// Gives the sector after the bad sector list.
    [[nodiscard]] u64 first_usable(const PartitionLayout& /*layout*/) const noexcept override {
        return std::max<u64>(1, bsl_start_ + bsl_count_);
    }
    /// Gives the last sector of a disk of 2^31 - 1 sectors at most.
    [[nodiscard]] u64 last_usable(const PartitionLayout& layout) const noexcept override {
        return std::min(layout.disk_sectors(), kMaxSectors) - 1;
    }
    /// Gives 64.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kMaxParts; }

    /// Fills the types; a FAT16 partition under 32 MiB is GEM, as GEMDOS needs.
    void fill_type(LayoutEntry& entry) const override {
        Typed<ExtendedScheme>::fill_type(entry);
        if (entry.type_id == "BGM" && entry.sectors != 0 && entry.sectors < 65536) {
            entry.type_id = "GEM";
        }
    }

    /// Checks the slots, the chain and the place of the XGM entry (not in slot 1).
    [[nodiscard]] Result<void> check(const PartitionLayout& layout) const override {
        if (auto base = Typed<ExtendedScheme>::check(layout); !base.ok()) {
            return base;
        }
        bool logical = false;
        std::array<bool, 4> slots{};
        for (const auto& e : layout.entries()) {
            logical = logical || e.logical;
            if (!e.logical && e.number <= 4) {
                slots[e.number - 1] = true;
            }
            if (e.type_id.size() != 3) {
                return fail(ErrorCode::invalid_argument,
                            "Partition " + std::to_string(e.number) + " needs an Atari id of three letters");
            }
        }
        if (logical && slots[1] && slots[2] && slots[3]) {
            return fail(ErrorCode::invalid_argument,
                        "The XGM entry of the logical partitions needs one of the slots 2 to 4");
        }
        return {};
    }

    /// Keeps the bad sector list and the boot code of the root sector that the disk has.
    void adopt(const PartitionTable& table) override {
        keep_root_ = true;
        if (table.label_ranges.size() >= 2) {
            bsl_start_ = table.label_ranges[1].first / 512;
            bsl_count_ = table.label_ranges[1].second / 512;
        } else {
            bsl_start_ = 0;
            bsl_count_ = 0;
        }
    }

    /// Gives the root sector, an extended root sector for each logical partition, and a new bad sector list.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        std::vector<u8> root(512, 0);
        bool boot = false;
        const auto old = previous_bytes(options, 0, 512);
        if (keep_root_ && !old.empty()) {
            std::copy(old.begin(), old.end(), root.begin());
            boot = word_sum(old.data()) == kBootSum;
        }
        std::fill(root.begin() + kIcd, root.end(), u8{0});
        put_be32(root.data() + kDiskSize, static_cast<u32>(std::min(layout.disk_sectors(), kMaxSectors)));
        put_be32(root.data() + kBslStart, static_cast<u32>(bsl_start_));
        put_be32(root.data() + kBslCount, static_cast<u32>(bsl_count_));
        const auto flag = [](const LayoutEntry& e) { return static_cast<u8>(kUsed | (e.bootable ? kBoot : 0)); };
        if (layout.entries().empty()) {
            for (usize i = 0; i < 4; ++i) {
                std::memcpy(root.data() + kAhdi + i * 12 + 1, kEmptySignature, 11);
            }
        }
        std::array<bool, 4> taken{};
        for (const auto& e : layout.entries()) {
            if (e.logical) {
                continue;
            }
            if (e.number <= 4) {
                put_entry(root.data() + kAhdi + (e.number - 1) * 12, flag(e), e.type_id, e.first, e.sectors);
                taken[e.number - 1] = true;
            } else {
                const bool known = std::find(std::begin(kIcdIds), std::end(kIcdIds), e.type_id) != std::end(kIcdIds);
                put_entry(root.data() + kIcd + (e.number - 5) * 12, flag(e), known ? e.type_id : "RAW", e.first,
                          e.sectors);
            }
        }
        const auto chain = ExtendedScheme::chain(layout);
        std::vector<TableWrite> writes;
        if (!chain.records.empty()) {
            const usize slot = taken[1] ? (taken[2] ? 3 : 2) : 1;
            put_entry(root.data() + kAhdi + slot * 12, kUsed, "XGM", chain.first, chain.sectors);
            for (const auto& r : chain.records) {
                std::vector<u8> ars(512, 0);
                put_entry(ars.data() + kAhdi, flag(*r.entry), r.entry->type_id, 1, r.entry->sectors);
                if (r.link_sectors != 0) {
                    put_entry(ars.data() + kAhdi + 12, kUsed, "XGM", r.link_offset, r.link_sectors);
                }
                seal(ars.data(), false);
                writes.push_back({r.record * 512, std::move(ars)});
            }
        }
        seal(root.data(), boot);
        writes.insert(writes.begin(), TableWrite{0, std::move(root)});
        if (!keep_root_) {
            // A new bad sector list, as HDX makes it: an empty list with A5h in byte 3 of its first sector.
            for (u64 s = 0; s < bsl_count_; ++s) {
                std::vector<u8> bsl(512, 0);
                bsl[3] = s == 0 ? 0xA5 : 0;
                writes.push_back({(bsl_start_ + s) * 512, std::move(bsl)});
            }
        }
        return writes;
    }

protected:
    /// Gives 12: the ICD entries have the numbers 5 to 12.
    [[nodiscard]] u32 extra_primary_numbers() const noexcept override { return 12; }
    /// Gives "Atari AHDI table".
    [[nodiscard]] const char* label_name() const noexcept override { return "Atari AHDI table"; }

private:
    u64 bsl_start_{1};       ///< The first sector of the bad sector list.
    u64 bsl_count_{1};       ///< The sectors of the bad sector list.
    bool keep_root_{false};  ///< The disk has a root sector whose boot code and boot state the render keeps.
};

/// The one scheme object that the reader uses for the names of the types.
const AtariScheme& rules() {
    static const AtariScheme kRules;
    return kRules;
}

/// Makes a partition of an entry, with a start from base.
Partition make_partition(const RawEntry& e, u32 number, u64 base, bool logical) {
    Partition p;
    p.number = number;
    p.offset = (base + e.start) * 512;
    p.bytes = u64{e.size} * 512;
    p.bootable = (e.flag & kBoot) != 0;
    p.logical = logical;
    p.type_id = e.id;
    LayoutEntry probe;
    probe.type_id = e.id;
    p.type = rules().type_text(probe);
    if (const auto* row = rules().find(probe); row != nullptr) {
        p.mbr_type = row->mbr_type;
    }
    return p;
}

/// Follows the chain of extended root sectors from the start of the XGM partition.
Result<bool> read_logical(BlockSource& source, PartitionTable& table, u32 extended, u32 disk, u64 total) {
    u64 record = extended;
    bool empty_allowed = true;
    u32 number = 5;
    for (u32 n = 0; n < kMaxParts; ++n) {
        if ((record + 1) * 512 > total || record >= disk) {
            return false;
        }
        auto s = read_at(source, record * 512, 512);
        if (!s.ok()) {
            return s.error();
        }
        const auto& ars = s.value();
        usize i = 0;
        while (i < 3 && (ars[kAhdi + i * 12] & kUsed) == 0) {
            ++i;
        }
        if (i == 3 && empty_allowed) {
            return true;  // GNU Parted writes an empty XGM partition before its first logical partition.
        }
        const auto data = entry_at(ars.data() + kAhdi + i * 12);
        if (i == 3 || data.id == "XGM" || !entry_valid(data, static_cast<u32>(disk - record))) {
            return false;
        }
        empty_allowed = false;
        add_partition(table, make_partition(data, number++, record, true), total);
        const auto link = entry_at(ars.data() + kAhdi + (i + 1) * 12);
        if ((link.flag & kUsed) == 0) {
            return true;
        }
        if (link.id != "XGM" || !entry_valid(link, disk - extended)) {
            return false;
        }
        record = u64{extended} + link.start;
    }
    return false;
}

}  // namespace

/// Makes the rules.
std::unique_ptr<TableScheme> make_atari_scheme() {
    return std::make_unique<AtariScheme>();
}

/// Checks the disk size, the bad sector list and each entry as GNU Parted does, then reads the primary entries, the
/// XGM chain or the ICD entries.
LabelRead read_atari_label(BlockSource& source, std::span<const u8> head) {
    const u64 total = source_bytes(source);
    const u8* root = head.data();
    const u64 disk_sectors = total / 512;
    const u32 disk = be32(root + kDiskSize);
    const bool dos_boot = (root[0] == 0xEB || root[0] == 0xE9) && root[510] == 0x55 && root[511] == 0xAA;
    if (dos_boot || disk_sectors > kMaxSectors || disk > disk_sectors || disk < 2) {
        return std::optional<PartitionTable>{};
    }
    const u32 bsl_start = be32(root + kBslStart);
    const u32 bsl_count = be32(root + kBslCount);
    if ((bsl_start != 0 || bsl_count != 0) && !range_ok(bsl_start, bsl_count, disk)) {
        return std::optional<PartitionTable>{};
    }
    u32 valid = 0;
    u32 signatures = 0;
    u32 xgm = 0;
    usize xgm_slot = 0;
    std::array<RawEntry, 4> entries;
    for (usize i = 0; i < 4; ++i) {
        entries[i] = entry_at(root + kAhdi + i * 12);
        if (entry_valid(entries[i], disk)) {
            ++valid;
            if (entries[i].id == "XGM") {
                ++xgm;
                xgm_slot = i;
            }
        } else if ((entries[i].flag & kUsed) != 0) {
            return std::optional<PartitionTable>{};
        }
        if (entries[i].flag == 0 && std::memcmp(root + kAhdi + i * 12 + 1, kEmptySignature, 11) == 0) {
            ++signatures;
        }
    }
    if ((valid == 0 && signatures != 4) || xgm > 1 || (xgm == 1 && xgm_slot == 0)) {
        return std::optional<PartitionTable>{};
    }
    PartitionTable table;
    table.scheme = PartitionScheme::atari;
    table.label_ranges.emplace_back(0, 512);
    if (bsl_count != 0) {
        table.label_ranges.emplace_back(u64{bsl_start} * 512, u64{bsl_count} * 512);
    }
    for (usize i = 0; i < 4; ++i) {
        const auto& e = entries[i];
        if ((e.flag & kUsed) == 0) {
            continue;
        }
        if (e.id == "XGM") {
            auto chain = read_logical(source, table, e.start, disk, total);
            if (!chain.ok()) {
                return chain.error();
            }
            if (!chain.value()) {
                return std::optional<PartitionTable>{};
            }
            continue;
        }
        add_partition(table, make_partition(e, static_cast<u32>(i + 1), 0, false), total);
    }
    const auto icd0 = entry_at(root + kIcd);
    const auto known = [](const RawEntry& e) {
        return std::find(std::begin(kIcdIds), std::end(kIcdIds), e.id) != std::end(kIcdIds);
    };
    if (xgm == 0 && valid != 0 && entry_valid(icd0, disk) && known(icd0)) {
        for (usize i = 0; i < 8; ++i) {
            const auto e = entry_at(root + kIcd + i * 12);
            if ((e.flag & kUsed) != 0 && known(e) && entry_valid(e, disk)) {
                add_partition(table, make_partition(e, static_cast<u32>(5 + i), 0, false), total);
            }
        }
    }
    std::stable_sort(table.partitions.begin(), table.partitions.end(),
                     [](const Partition& a, const Partition& b) { return a.number < b.number; });
    return std::optional<PartitionTable>{std::move(table)};
}

}  // namespace dc::fs
