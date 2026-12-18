// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/partition_layout.hpp>

#include <deckcast/fs/fat32.hpp>

#include "le_bytes.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <random>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

using detail::put_le32;
using detail::put_le64;

/// The GPT entries that a new table has, and their size: 128 entries of 128 bytes (16 KiB).
constexpr u32 kGptEntries = 128;
constexpr u32 kGptEntryBytes = 128;
constexpr u64 kGptArrayBytes = u64{kGptEntries} * kGptEntryBytes;
/// The bytes of a GPT header.
constexpr u32 kGptHeaderBytes = 92;
/// The most UTF-16 code units of a GPT name.
constexpr usize kGptNameUnits = 36;

/// The kinds that a program offers.
constexpr PartitionKind kKinds[] = {
    {"fat32", "FAT32", 0x0C, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"},
    {"ntfs", "NTFS or exFAT", 0x07, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"},
    {"fat16", "FAT16", 0x0E, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"},
    {"efi", "EFI system", 0xEF, "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"},
    {"linux", "Linux file system", 0x83, "0FC63DAF-8483-4772-8E79-3D69D8477DE4"},
    {"swap", "Linux swap", 0x82, "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F"},
    {"hfsplus", "Apple HFS+", 0xAF, "48465300-0000-11AA-AA11-00306543ECAC"},
    {"recovery", "Windows recovery", 0x27, "DE94BBA4-06D1-4D40-A16A-BFD50179D6AC"},
    {"bios-boot", "BIOS boot", 0xEF, "21686148-6449-6E6F-744E-656564454649"},
};

/// The MBR types with a GPT type that kKinds does not give.
constexpr std::pair<u8, std::string_view> kMoreMbrTypes[] = {
    {0x01, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"}, {0x04, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"},
    {0x06, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"}, {0x0B, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"},
    {0x8E, "E6D6D379-F507-44C2-A23C-238F2A3DF928"}, {0xFD, "A19D880F-05FC-4D3B-A006-743F0F84911E"},
    {0xA5, "516E7CB4-6ECF-11D6-8FF8-00022D09712B"}, {0xFB, "AA31E02A-400F-11DB-9590-000C2911D1B8"},
};

/// The basic data GUID, for an MBR type without a GPT type.
constexpr std::string_view kBasicData = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";

/// Tells if all 16 bytes of a GUID are zero.
bool zero_guid(const std::array<u8, 16>& guid) noexcept {
    return std::all_of(guid.begin(), guid.end(), [](u8 b) { return b == 0; });
}

/// Gives a random GUID of version 4 (RFC 9562), in the byte order of the disk.
std::array<u8, 16> random_guid() {
    static thread_local std::random_device device;
    std::array<u8, 16> g{};
    for (auto& b : g) {
        b = static_cast<u8>(device());
    }
    g[7] = static_cast<u8>((g[7] & 0x0FU) | 0x40U);  // The version is in the high nibble of the third field.
    g[8] = static_cast<u8>((g[8] & 0x3FU) | 0x80U);  // The variant.
    return g;
}

/// Counts the UTF-16 code units of UTF-8 text, and writes them when out is not null. Bad bytes count as U+FFFD.
usize utf8_to_utf16le(std::string_view text, u8* out, usize max_units) {
    usize units = 0;
    const auto put = [&](u32 unit) {
        if (out != nullptr && units < max_units) {
            out[units * 2] = static_cast<u8>(unit);
            out[units * 2 + 1] = static_cast<u8>(unit >> 8U);
        }
        ++units;
    };
    for (usize i = 0; i < text.size();) {
        const auto c = static_cast<u8>(text[i]);
        u32 cp = 0xFFFD;
        usize length = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0U) == 0xC0U && i + 1 < text.size()) {
            cp = ((c & 0x1FU) << 6U) | (static_cast<u8>(text[i + 1]) & 0x3FU);
            length = 2;
        } else if ((c & 0xF0U) == 0xE0U && i + 2 < text.size()) {
            cp = ((c & 0x0FU) << 12U) | ((static_cast<u8>(text[i + 1]) & 0x3FU) << 6U) |
                 (static_cast<u8>(text[i + 2]) & 0x3FU);
            length = 3;
        } else if ((c & 0xF8U) == 0xF0U && i + 3 < text.size()) {
            cp = ((c & 0x07U) << 18U) | ((static_cast<u8>(text[i + 1]) & 0x3FU) << 12U) |
                 ((static_cast<u8>(text[i + 2]) & 0x3FU) << 6U) | (static_cast<u8>(text[i + 3]) & 0x3FU);
            length = 4;
        }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            put(0xD800 + (cp >> 10U));
            put(0xDC00 + (cp & 0x3FFU));
        } else {
            put(cp);
        }
        i += length;
    }
    return units;
}

}  // namespace

/// The rules of one partition table scheme: its usable sectors, its number of partitions, its own checks and its
/// render. PartitionLayout keeps one subclass for its scheme.
class TableScheme {
public:
    /// Frees the rules.
    virtual ~TableScheme() = default;
    /// Gives a copy of the rules.
    [[nodiscard]] virtual std::unique_ptr<TableScheme> clone() const = 0;
    /// Gives the first sector that a partition can use.
    [[nodiscard]] virtual u64 first_usable(u64 disk_sectors, u32 sector_bytes) const noexcept = 0;
    /// Gives the last sector that a partition can use.
    [[nodiscard]] virtual u64 last_usable(u64 disk_sectors, u32 sector_bytes) const noexcept = 0;
    /// Gives the most partitions.
    [[nodiscard]] virtual u32 max_partitions() const noexcept = 0;
    /// Gives the first free number for a new entry.
    [[nodiscard]] virtual Result<u32> free_number(const std::vector<LayoutEntry>& entries, bool logical) const = 0;
    /// Checks the rules of the scheme that the common checks do not cover.
    [[nodiscard]] virtual Result<void> check(const std::vector<LayoutEntry>& entries) const = 0;
    /// Gives the sectors of the table.
    [[nodiscard]] virtual Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                                 const TableWriteOptions& options) const = 0;
};

namespace {

/// Gives the sectors of a GPT entry array: 16 KiB rounded up to whole sectors.
u64 gpt_array_sectors(u32 sector_bytes) noexcept {
    return (kGptArrayBytes + sector_bytes - 1) / sector_bytes;
}

/// Makes an MBR sector with entries in their slots (slot i for primary number i + 1). Empty slots are zeros.
Result<std::array<u8, 512>> mbr_sector(const std::array<std::optional<MbrPartition>, 4>& slots,
                                       std::span<const u8> code, u32 signature) {
    std::vector<MbrPartition> list;
    for (const auto& slot : slots) {
        list.push_back(slot.value_or(MbrPartition{}));
    }
    auto sector = make_mbr(list, code, signature);
    if (!sector.ok()) {
        return sector;
    }
    for (usize i = 0; i < 4; ++i) {
        if (!slots[i]) {
            std::fill_n(sector.value().begin() + 446 + static_cast<std::ptrdiff_t>(16 * i), 16, u8{0});
        }
    }
    return sector;
}

/// Pads a sector of 512 bytes to the sector size with zeros.
std::vector<u8> padded(std::span<const u8> bytes, u32 sector_bytes) {
    std::vector<u8> out(std::max<usize>(sector_bytes, bytes.size()), 0);
    std::copy(bytes.begin(), bytes.end(), out.begin());
    return out;
}

/// The MBR rules: 32-bit sector numbers, four slots, and logical partitions behind extended boot records.
class MbrScheme final : public TableScheme {
public:
    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<MbrScheme>(); }

    /// Gives sector 1: only the MBR comes before it.
    [[nodiscard]] u64 first_usable(u64 /*disk_sectors*/, u32 /*sector_bytes*/) const noexcept override { return 1; }

    /// Gives the last sector of the disk, or the last one that 32 bits give.
    [[nodiscard]] u64 last_usable(u64 disk_sectors, u32 /*sector_bytes*/) const noexcept override {
        return std::min<u64>(disk_sectors, 0xFFFFFFFFULL) - 1;
    }

    /// Gives 4 primary partitions; with logical ones, more (3 primary, the extended, and up to 124 logical).
    [[nodiscard]] u32 max_partitions() const noexcept override { return 127; }

    /// Gives the first free slot from 1 to 4, or the next logical number from 5.
    [[nodiscard]] Result<u32> free_number(const std::vector<LayoutEntry>& entries, bool logical) const override {
        std::set<u32> used;
        bool any_logical = false;
        for (const auto& e : entries) {
            used.insert(e.number);
            any_logical = any_logical || e.logical;
        }
        if (logical) {
            u32 n = 5;
            while (used.count(n) != 0) {
                ++n;
            }
            return n;
        }
        // The extended partition takes one slot when there are logical partitions.
        const u32 slots = any_logical ? 3 : 4;
        u32 primary = 0;
        for (u32 n = 1; n <= 4; ++n) {
            primary += used.count(n) != 0 ? 1U : 0U;
        }
        if (primary >= slots) {
            return fail(ErrorCode::unsupported,
                        "The MBR has no free primary slot: add a logical partition, or convert the table to GPT");
        }
        for (u32 n = 1; n <= 4; ++n) {
            if (used.count(n) == 0) {
                return n;
            }
        }
        return fail(ErrorCode::unsupported, "The MBR has no free primary slot");
    }

    /// Checks the numbers, the slots, the 32-bit limits, the order of the logical partitions and their record sectors.
    [[nodiscard]] Result<void> check(const std::vector<LayoutEntry>& entries) const override {
        u32 primary = 0;
        std::vector<const LayoutEntry*> logical;
        for (const auto& e : entries) {
            if (e.first > 0xFFFFFFFFULL || e.sectors > 0xFFFFFFFFULL) {
                return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(e.number) +
                                                             " is past the 2 TiB limit of an MBR (with "
                                                             "512-byte sectors): use GPT");
            }
            if (e.mbr_type == 0 || is_extended_mbr_type(e.mbr_type)) {
                return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(e.number) +
                                                             " needs an MBR type other than 00h and an "
                                                             "extended type");
            }
            if (e.logical) {
                if (e.number < 5) {
                    return fail(ErrorCode::invalid_argument, "A logical partition has a number of 5 or more");
                }
                logical.push_back(&e);
            } else {
                if (e.number < 1 || e.number > 4) {
                    return fail(ErrorCode::invalid_argument, "A primary partition has a number from 1 to 4");
                }
                ++primary;
            }
        }
        if (primary + (logical.empty() ? 0 : 1) > 4) {
            return fail(ErrorCode::invalid_argument,
                        "The MBR has four slots: the primary partitions and the extended partition do not fit");
        }
        if (logical.empty()) {
            return {};
        }
        // The logical partitions are one run in the extended partition, each with its record in the sector before
        // it, and no primary partition in the run.
        const u64 run_first = logical.front()->first - 1;
        const u64 run_end = logical.back()->end();
        for (usize i = 0; i < logical.size(); ++i) {
            const u64 record = logical[i]->first - 1;
            if (logical[i]->first < 2) {
                return fail(ErrorCode::invalid_argument, "A logical partition needs a free sector before it");
            }
            if (i > 0 && record < logical[i - 1]->end()) {
                return fail(ErrorCode::invalid_argument,
                            "Logical partition " + std::to_string(logical[i]->number) +
                                " needs a free sector before it for its extended boot record");
            }
            if (logical[i]->number != 5 + i) {
                return fail(ErrorCode::invalid_argument,
                            "The logical partitions have the numbers 5, 6, 7 and up in the order of the disk");
            }
        }
        for (const auto& e : entries) {
            if (!e.logical && e.first < run_end && e.end() > run_first) {
                return fail(ErrorCode::invalid_argument,
                            "Primary partition " + std::to_string(e.number) + " is between logical partitions");
            }
            if (!e.logical && e.end() > run_first && e.first < run_first) {
                return fail(ErrorCode::invalid_argument, "Primary partition " + std::to_string(e.number) +
                                                             " overlaps the first extended boot record");
            }
        }
        return {};
    }

    /// Gives the MBR, then an extended boot record for each logical partition.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        const u32 sb = layout.sector_bytes();
        std::array<std::optional<MbrPartition>, 4> slots{};
        std::vector<const LayoutEntry*> logical;
        for (const auto& e : layout.entries()) {
            if (e.logical) {
                logical.push_back(&e);
                continue;
            }
            slots[e.number - 1] =
                MbrPartition{e.mbr_type, e.bootable, static_cast<u32>(e.first), static_cast<u32>(e.sectors)};
        }
        const u64 extended_first = logical.empty() ? 0 : logical.front()->first - 1;
        if (!logical.empty()) {
            const auto free_slot = std::find_if(slots.begin(), slots.end(), [](const auto& s) { return !s; });
            *free_slot = MbrPartition{0x0F, false, static_cast<u32>(extended_first),
                                      static_cast<u32>(logical.back()->end() - extended_first)};
        }
        const std::span<const u8> code =
            options.boot_code.empty() ? no_bios_boot_code() : std::span<const u8>(options.boot_code);
        auto mbr = mbr_sector(slots, code, layout.disk_signature());
        if (!mbr.ok()) {
            return mbr.error();
        }
        std::vector<TableWrite> writes;
        writes.push_back({0, padded(mbr.value(), sb)});
        for (usize i = 0; i < logical.size(); ++i) {
            const u64 record = logical[i]->first - 1;
            std::array<std::optional<MbrPartition>, 4> ebr{};
            ebr[0] = MbrPartition{logical[i]->mbr_type, logical[i]->bootable, 1, static_cast<u32>(logical[i]->sectors)};
            if (i + 1 < logical.size()) {
                const u64 next = logical[i + 1]->first - 1;
                ebr[1] = MbrPartition{0x05, false, static_cast<u32>(next - extended_first),
                                      static_cast<u32>(logical[i + 1]->end() - next)};
            }
            auto sector = mbr_sector(ebr, {}, 0);
            if (!sector.ok()) {
                return sector.error();
            }
            writes.push_back({record * sb, padded(sector.value(), sb)});
        }
        if (options.clear_other && layout.disk_sectors() > 2) {
            // Zero the GPT headers so that no reader finds an old GPT behind the new MBR.
            const u64 array = gpt_array_sectors(sb);
            const bool lba1_free = std::none_of(layout.entries().begin(), layout.entries().end(),
                                                [](const LayoutEntry& e) { return e.first <= 1; }) &&
                                   (logical.empty() || extended_first > 1);
            if (lba1_free) {
                writes.push_back({u64{sb}, std::vector<u8>(sb, 0)});
            }
            const u64 last = layout.disk_sectors() - 1;
            const bool last_free = std::none_of(layout.entries().begin(), layout.entries().end(),
                                                [&](const LayoutEntry& e) { return e.end() > last; });
            if (last_free && last > array) {
                writes.push_back({last * sb, std::vector<u8>(sb, 0)});
            }
        }
        return writes;
    }
};

/// The GPT rules: 128 entries of 128 bytes, a primary copy at the start and a backup copy at the end.
class GptScheme final : public TableScheme {
public:
    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<GptScheme>(); }

    /// Gives the sector after the primary array: 34 with 512-byte sectors, 6 with 4096-byte sectors.
    [[nodiscard]] u64 first_usable(u64 /*disk_sectors*/, u32 sector_bytes) const noexcept override {
        return 2 + gpt_array_sectors(sector_bytes);
    }

    /// Gives the sector before the backup array.
    [[nodiscard]] u64 last_usable(u64 disk_sectors, u32 sector_bytes) const noexcept override {
        const u64 tail = 1 + gpt_array_sectors(sector_bytes);
        return disk_sectors > tail ? disk_sectors - tail - 1 : 0;
    }

    /// Gives 128.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kGptEntries; }

    /// Gives the first free entry from 1.
    [[nodiscard]] Result<u32> free_number(const std::vector<LayoutEntry>& entries, bool /*logical*/) const override {
        std::set<u32> used;
        for (const auto& e : entries) {
            used.insert(e.number);
        }
        for (u32 n = 1; n <= kGptEntries; ++n) {
            if (used.count(n) == 0) {
                return n;
            }
        }
        return fail(ErrorCode::unsupported, "The GPT has no free entry");
    }

    /// Checks the numbers, the types and the names.
    [[nodiscard]] Result<void> check(const std::vector<LayoutEntry>& entries) const override {
        for (const auto& e : entries) {
            if (e.number < 1 || e.number > kGptEntries) {
                return fail(ErrorCode::invalid_argument, "A GPT partition has a number from 1 to 128");
            }
            if (e.logical) {
                return fail(ErrorCode::invalid_argument, "A GPT has no logical partitions");
            }
            if (zero_guid(e.type_guid)) {
                return fail(ErrorCode::invalid_argument,
                            "Partition " + std::to_string(e.number) + " needs a GPT type GUID");
            }
            if (utf8_to_utf16le(e.name, nullptr, 0) > kGptNameUnits) {
                return fail(ErrorCode::invalid_argument,
                            "The name of partition " + std::to_string(e.number) + " is longer than 36 characters");
            }
        }
        return {};
    }

    /// Gives the protective MBR, the primary header and array, and the backup array and header.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        const u32 sb = layout.sector_bytes();
        const u64 disk = layout.disk_sectors();
        const u64 array_sectors = gpt_array_sectors(sb);
        const auto new_guid = options.new_guid ? options.new_guid : random_guid;
        std::vector<u8> array(static_cast<usize>(array_sectors * sb), 0);
        for (const auto& e : layout.entries()) {
            u8* p = array.data() + static_cast<usize>(e.number - 1) * kGptEntryBytes;
            std::memcpy(p, e.type_guid.data(), 16);
            const auto guid = zero_guid(e.guid) ? new_guid() : e.guid;
            std::memcpy(p + 16, guid.data(), 16);
            put_le64(p + 32, e.first);
            put_le64(p + 40, e.end() - 1);
            put_le64(p + 48, (e.attributes & ~u64{4}) | (e.bootable ? u64{4} : 0));
            utf8_to_utf16le(e.name, p + 56, kGptNameUnits);
        }
        const u32 array_crc = gpt_crc32(std::span<const u8>(array.data(), kGptArrayBytes));
        const auto disk_guid = zero_guid(layout.disk_guid()) ? new_guid() : layout.disk_guid();
        const u64 last = disk - 1;
        const auto header = [&](u64 self, u64 other, u64 entries_lba) {
            std::vector<u8> h(sb, 0);
            std::memcpy(h.data(), "EFI PART", 8);
            put_le32(h.data() + 8, 0x00010000);
            put_le32(h.data() + 12, kGptHeaderBytes);
            put_le64(h.data() + 24, self);
            put_le64(h.data() + 32, other);
            put_le64(h.data() + 40, first_usable(disk, sb));
            put_le64(h.data() + 48, last_usable(disk, sb));
            std::memcpy(h.data() + 56, disk_guid.data(), 16);
            put_le64(h.data() + 72, entries_lba);
            put_le32(h.data() + 80, kGptEntries);
            put_le32(h.data() + 84, kGptEntryBytes);
            put_le32(h.data() + 88, array_crc);
            put_le32(h.data() + 16, gpt_crc32(std::span<const u8>(h.data(), kGptHeaderBytes)));
            return h;
        };
        const std::array<std::optional<MbrPartition>, 4> protective{
            MbrPartition{0xEE, false, 1, static_cast<u32>(std::min<u64>(disk - 1, 0xFFFFFFFFULL))}};
        const std::span<const u8> code =
            options.boot_code.empty() ? no_bios_boot_code() : std::span<const u8>(options.boot_code);
        auto mbr = mbr_sector(protective, code, 0);
        if (!mbr.ok()) {
            return mbr.error();
        }
        std::vector<TableWrite> writes;
        writes.push_back({0, padded(mbr.value(), sb)});
        writes.push_back({u64{sb}, header(1, last, 2)});
        writes.push_back({2 * u64{sb}, array});
        writes.push_back({(last - array_sectors) * sb, array});
        writes.push_back({last * sb, header(last, 1, last - array_sectors)});
        return writes;
    }
};

/// Makes the rules of a scheme, or nothing for a scheme without rules here.
std::unique_ptr<TableScheme> rules_of(PartitionScheme scheme) {
    switch (scheme) {
        case PartitionScheme::mbr: return std::make_unique<MbrScheme>();
        case PartitionScheme::gpt: return std::make_unique<GptScheme>();
        case PartitionScheme::none:
        case PartitionScheme::apple: break;
    }
    return nullptr;
}

}  // namespace

/// Gives the table of kinds.
std::span<const PartitionKind> partition_kinds() noexcept {
    return kKinds;
}

/// Looks for the key in the table of kinds.
const PartitionKind* find_partition_kind(std::string_view key) noexcept {
    for (const auto& k : kKinds) {
        if (k.key == key) {
            return &k;
        }
    }
    return nullptr;
}

/// Looks for the type byte in the table of kinds, then in the other known types.
std::array<u8, 16> gpt_type_of_mbr_type(u8 mbr_type) {
    for (const auto& k : kKinds) {
        if (k.mbr_type == mbr_type && k.key != "bios-boot") {
            return *parse_guid(k.gpt_type);
        }
    }
    for (const auto& [type, guid] : kMoreMbrTypes) {
        if (type == mbr_type) {
            return *parse_guid(guid);
        }
    }
    return *parse_guid(kBasicData);
}

/// Looks for the GUID in the table of kinds, then in the other known types.
u8 mbr_type_of_gpt_type(const std::array<u8, 16>& type_guid) {
    for (const auto& k : kKinds) {
        if (*parse_guid(k.gpt_type) == type_guid) {
            return k.mbr_type;
        }
    }
    for (const auto& [type, guid] : kMoreMbrTypes) {
        if (*parse_guid(guid) == type_guid) {
            return type;
        }
    }
    return 0;
}

/// Keeps the scheme, the sizes and the rules of the scheme.
PartitionLayout::PartitionLayout(PartitionScheme scheme, u64 disk_sectors, u32 sector_bytes)
    : scheme_(scheme), disk_sectors_(disk_sectors), sector_bytes_(sector_bytes), rules_(rules_of(scheme)) {}

/// Copies the layout and its rules.
PartitionLayout::PartitionLayout(const PartitionLayout& other)
    : scheme_(other.scheme_),
      disk_sectors_(other.disk_sectors_),
      sector_bytes_(other.sector_bytes_),
      rules_(other.rules_->clone()),
      disk_signature_(other.disk_signature_),
      disk_guid_(other.disk_guid_),
      entries_(other.entries_) {}

/// Copies the layout and its rules.
PartitionLayout& PartitionLayout::operator=(const PartitionLayout& other) {
    if (this != &other) {
        *this = PartitionLayout(other);
    }
    return *this;
}

/// Takes the contents of a layout.
PartitionLayout::PartitionLayout(PartitionLayout&&) noexcept = default;
/// Takes the contents of a layout.
PartitionLayout& PartitionLayout::operator=(PartitionLayout&&) noexcept = default;
/// Frees the rules.
PartitionLayout::~PartitionLayout() = default;

/// Checks the scheme, the sector size and the size, then makes the empty table.
Result<PartitionLayout> PartitionLayout::make(PartitionScheme scheme, u64 disk_bytes, u32 sector_bytes) {
    if (scheme != PartitionScheme::mbr && scheme != PartitionScheme::gpt) {
        return fail(ErrorCode::invalid_argument, "A new partition table is MBR or GPT");
    }
    if (sector_bytes != 512 && sector_bytes != 4096) {
        return fail(ErrorCode::invalid_argument, "The sector size is 512 or 4096 bytes");
    }
    PartitionLayout layout(scheme, disk_bytes / sector_bytes, sector_bytes);
    if (layout.last_usable() < layout.first_usable() + align_bytes / sector_bytes) {
        return fail(ErrorCode::invalid_argument, "The disk is too small for a partition table and a partition");
    }
    return layout;
}

/// Copies the partitions of the table into entries, then checks them.
Result<PartitionLayout> PartitionLayout::from_table(const PartitionTable& table, u64 disk_bytes, u32 sector_bytes) {
    if (table.scheme != PartitionScheme::mbr && table.scheme != PartitionScheme::gpt) {
        return fail(ErrorCode::unsupported,
                    std::string("Dub changes MBR and GPT tables, not ") + to_string(table.scheme));
    }
    const u32 sb = table.scheme == PartitionScheme::gpt ? table.sector_bytes : sector_bytes;
    auto made = make(table.scheme, disk_bytes, sb);
    if (!made.ok()) {
        return made.error();
    }
    PartitionLayout layout = std::move(made).value();
    layout.disk_signature_ = table.disk_signature;
    layout.disk_guid_ = table.disk_guid;
    for (const auto& p : table.partitions) {
        LayoutEntry e;
        e.number = p.number;
        e.first = p.offset / sb;
        e.sectors = p.bytes / sb;
        e.mbr_type = p.mbr_type;
        e.logical = table.scheme == PartitionScheme::mbr && p.number >= 5;
        e.bootable = p.bootable;
        e.type_guid = p.type_guid;
        e.guid = p.guid;
        e.attributes = p.attributes;
        e.name = p.name;
        layout.entries_.push_back(std::move(e));
    }
    layout.sort_entries();
    if (auto valid = layout.validate(); !valid.ok()) {
        return valid.error();
    }
    return layout;
}

/// Asks the rules.
u64 PartitionLayout::first_usable() const noexcept {
    return rules_->first_usable(disk_sectors_, sector_bytes_);
}

/// Asks the rules.
u64 PartitionLayout::last_usable() const noexcept {
    return rules_->last_usable(disk_sectors_, sector_bytes_);
}

/// Asks the rules.
u32 PartitionLayout::max_partitions() const noexcept {
    return rules_->max_partitions();
}

/// Looks for the number.
const LayoutEntry* PartitionLayout::find(u32 number) const noexcept {
    const auto it =
        std::find_if(entries_.begin(), entries_.end(), [&](const LayoutEntry& e) { return e.number == number; });
    return it == entries_.end() ? nullptr : &*it;
}

/// Looks for the number, for a change.
LayoutEntry* PartitionLayout::entry(u32 number) noexcept {
    const auto it =
        std::find_if(entries_.begin(), entries_.end(), [&](const LayoutEntry& e) { return e.number == number; });
    return it == entries_.end() ? nullptr : &*it;
}

/// Sorts by the first sector.
void PartitionLayout::sort_entries() {
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const LayoutEntry& a, const LayoutEntry& b) { return a.first < b.first; });
}

/// Checks the range of one entry against the usable sectors and the other entries.
Result<void> PartitionLayout::check_place(const LayoutEntry& entry, u32 skip) const {
    if (entry.sectors == 0) {
        return fail(ErrorCode::invalid_argument, "A partition has one sector at least");
    }
    if (entry.first < first_usable() || entry.end() - 1 > last_usable() || entry.end() < entry.first) {
        return fail(ErrorCode::invalid_argument,
                    "Partition " + std::to_string(entry.number) + " is outside the usable sectors " +
                        std::to_string(first_usable()) + " to " + std::to_string(last_usable()));
    }
    for (const auto& other : entries_) {
        if (other.number == skip) {
            continue;
        }
        if (entry.first < other.end() && other.first < entry.end()) {
            return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(entry.number) +
                                                         " overlaps partition " + std::to_string(other.number));
        }
    }
    return {};
}

/// Gives the gaps between the entries, with each start rounded up to 1 MiB.
std::vector<std::pair<u64, u64>> PartitionLayout::free_ranges() const {
    const u64 align = std::max<u64>(1, align_bytes / sector_bytes_);
    std::vector<std::pair<u64, u64>> out;
    u64 cursor = first_usable();
    const auto add = [&](u64 from, u64 to) {
        const u64 start = (from + align - 1) / align * align;
        if (to > start && to - start >= align) {
            out.emplace_back(start, to);
        }
    };
    for (const auto& e : entries_) {
        // A logical MBR partition needs the sector before it for its record.
        const u64 reserved = e.logical ? 1 : 0;
        if (e.first > cursor + reserved) {
            add(cursor, e.first - reserved);
        }
        cursor = std::max(cursor, e.end());
    }
    add(cursor, last_usable() + 1);
    return out;
}

/// Fills the number, the place and the types, checks the entry and the whole layout, and keeps it.
Result<u32> PartitionLayout::add(LayoutEntry entry) {
    if (scheme_ == PartitionScheme::gpt) {
        entry.logical = false;
    }
    if (entries_.size() >= max_partitions()) {
        return fail(ErrorCode::unsupported, "The table has no room for one more partition");
    }
    if (entry.number == 0) {
        auto number = rules_->free_number(entries_, entry.logical);
        if (!number.ok()) {
            return number.error();
        }
        entry.number = number.value();
    } else if (find(entry.number) != nullptr) {
        return fail(ErrorCode::conflict, "Partition " + std::to_string(entry.number) + " is already in the table");
    }
    if (entry.first == 0) {
        const auto ranges = free_ranges();
        const auto it = std::find_if(ranges.begin(), ranges.end(), [&](const auto& r) {
            const u64 start = r.first + (entry.logical ? std::max<u64>(1, align_bytes / sector_bytes_) : 0);
            return start < r.second && (entry.sectors == 0 || r.second - start >= entry.sectors);
        });
        if (it == ranges.end()) {
            return fail(ErrorCode::invalid_argument, "The disk has no free range for the partition");
        }
        // A logical partition starts one aligned step later, so that its record has the sector before it.
        entry.first = it->first + (entry.logical ? std::max<u64>(1, align_bytes / sector_bytes_) : 0);
        if (entry.sectors == 0) {
            // All of the range, with its end at a whole MiB when the range has one.
            const u64 align = std::max<u64>(1, align_bytes / sector_bytes_);
            const u64 end = it->second / align * align > entry.first ? it->second / align * align : it->second;
            entry.sectors = end - entry.first;
        }
    }
    if (zero_guid(entry.type_guid)) {
        entry.type_guid = gpt_type_of_mbr_type(entry.mbr_type == 0 ? 0x07 : entry.mbr_type);
    }
    if (entry.mbr_type == 0) {
        entry.mbr_type = mbr_type_of_gpt_type(entry.type_guid);
        if (entry.mbr_type == 0) {
            entry.mbr_type = 0x07;
        }
    }
    if (auto placed = check_place(entry, 0); !placed.ok()) {
        return placed.error();
    }
    PartitionLayout next(*this);
    next.entries_.push_back(entry);
    next.sort_entries();
    if (auto valid = next.validate(); !valid.ok()) {
        return valid.error();
    }
    *this = std::move(next);
    return entry.number;
}

/// Removes the entry, and numbers the logical ones again (5, 6, ...) as an MBR has them.
Result<void> PartitionLayout::remove(u32 number) {
    const auto it =
        std::find_if(entries_.begin(), entries_.end(), [&](const LayoutEntry& e) { return e.number == number; });
    if (it == entries_.end()) {
        return fail(ErrorCode::not_found, "The table has no partition " + std::to_string(number));
    }
    entries_.erase(it);
    u32 next = 5;
    for (auto& e : entries_) {
        if (e.logical) {
            e.number = next++;
        }
    }
    return {};
}

/// Changes the size on a copy, checks the copy, and keeps it.
Result<void> PartitionLayout::resize(u32 number, u64 sectors) {
    const LayoutEntry* found = find(number);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "The table has no partition " + std::to_string(number));
    }
    LayoutEntry changed = *found;
    changed.sectors = sectors;
    if (auto placed = check_place(changed, number); !placed.ok()) {
        return placed;
    }
    PartitionLayout next(*this);
    *next.entry(number) = changed;
    if (auto valid = next.validate(); !valid.ok()) {
        return valid;
    }
    *this = std::move(next);
    return {};
}

/// Changes the start on a copy, checks the copy, and keeps it.
Result<void> PartitionLayout::move(u32 number, u64 first) {
    const LayoutEntry* found = find(number);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "The table has no partition " + std::to_string(number));
    }
    LayoutEntry changed = *found;
    changed.first = first;
    if (auto placed = check_place(changed, number); !placed.ok()) {
        return placed;
    }
    PartitionLayout next(*this);
    *next.entry(number) = changed;
    next.sort_entries();
    if (auto valid = next.validate(); !valid.ok()) {
        return valid;
    }
    *this = std::move(next);
    return {};
}

/// Copies the fields other than the number and the place, checks the result, and keeps it.
Result<void> PartitionLayout::update(u32 number, const LayoutEntry& fields) {
    const LayoutEntry* found = find(number);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "The table has no partition " + std::to_string(number));
    }
    LayoutEntry changed = fields;
    changed.number = found->number;
    changed.first = found->first;
    changed.sectors = found->sectors;
    changed.logical = found->logical;
    PartitionLayout next(*this);
    *next.entry(number) = changed;
    if (auto valid = next.validate(); !valid.ok()) {
        return valid;
    }
    *this = std::move(next);
    return {};
}

/// Checks each place and each pair, then the rules of the scheme.
Result<void> PartitionLayout::validate() const {
    std::set<u32> numbers;
    for (const auto& e : entries_) {
        if (!numbers.insert(e.number).second) {
            return fail(ErrorCode::invalid_argument, "Two partitions have the number " + std::to_string(e.number));
        }
        if (auto placed = check_place(e, e.number); !placed.ok()) {
            return placed;
        }
    }
    return rules_->check(entries_);
}

/// Copies the entries into a layout of the other scheme, with the types of the other scheme.
Result<PartitionLayout> PartitionLayout::converted(PartitionScheme to) const {
    auto made = make(to, disk_sectors_ * sector_bytes_, sector_bytes_);
    if (!made.ok()) {
        return made.error();
    }
    PartitionLayout out = std::move(made).value();
    out.disk_signature_ = disk_signature_;
    out.disk_guid_ = disk_guid_;
    const bool all_primary = entries_.size() <= 4;
    u32 number = 1;
    for (const auto& source : entries_) {
        LayoutEntry e = source;
        if (to == PartitionScheme::gpt) {
            e.logical = false;
            e.number = number++;
            if (zero_guid(e.type_guid)) {
                e.type_guid = gpt_type_of_mbr_type(e.mbr_type);
            }
        } else {
            const u8 mbr = mbr_type_of_gpt_type(e.type_guid);
            e.mbr_type = mbr != 0 ? mbr : (e.mbr_type != 0 ? e.mbr_type : u8{0x07});
            e.logical = !all_primary && number > 3;
            e.number = e.logical ? 5 + (number - 4) : number;
            ++number;
        }
        out.entries_.push_back(std::move(e));
    }
    out.sort_entries();
    if (auto valid = out.validate(); !valid.ok()) {
        return valid.error();
    }
    return out;
}

/// Asks the rules of the scheme for the sectors.
Result<std::vector<TableWrite>> render_partition_layout(const PartitionLayout& layout,
                                                        const TableWriteOptions& options) {
    if (auto valid = layout.validate(); !valid.ok()) {
        return valid.error();
    }
    if (options.boot_code.size() > 440) {
        return fail(ErrorCode::invalid_argument, "The boot code of an MBR has 440 bytes at most");
    }
    auto rules = rules_of(layout.scheme());
    return rules->render(layout, options);
}

/// Checks the geometry, renders, writes each part and flushes.
Result<void> write_partition_layout(RawDrive& drive, const PartitionLayout& layout, const TableWriteOptions& options) {
    if (drive.sector_size() != layout.sector_bytes()) {
        return fail(ErrorCode::invalid_argument, "The layout has sectors of " + std::to_string(layout.sector_bytes()) +
                                                     " bytes, the drive " + std::to_string(drive.sector_size()));
    }
    if (drive.size() / drive.sector_size() < layout.disk_sectors()) {
        return fail(ErrorCode::invalid_argument, "The layout is larger than the drive");
    }
    auto writes = render_partition_layout(layout, options);
    if (!writes.ok()) {
        return writes.error();
    }
    for (const auto& w : writes.value()) {
        if (auto written = drive.write(w.offset, w.data); !written.ok()) {
            return written;
        }
    }
    return drive.flush();
}

}  // namespace dc::fs
