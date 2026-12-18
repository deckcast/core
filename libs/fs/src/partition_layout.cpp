// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/partition_layout.hpp>

#include <deckcast/fs/fat32.hpp>

#include "le_bytes.hpp"
#include "table_scheme.hpp"

#include <algorithm>
#include <cstdio>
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
    {"bsd", "BSD (UFS)", 0xA5, "516E7CB6-6ECF-11D6-8FF8-00022D09712B"},
    {"lvm", "Linux LVM", 0x8E, "E6D6D379-F507-44C2-A23C-238F2A3DF928"},
    {"raid", "Linux RAID", 0xFD, "A19D880F-05FC-4D3B-A006-743F0F84911E"},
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

/// The geometries that a new table with cylinders can get, in order of preference.
constexpr std::pair<u32, u32> kGeometries[] = {{4, 32}, {16, 32}, {64, 32}, {128, 64}, {128, 128}, {255, 255}};

/// Gives the error of a partition number that the scheme does not have.
Error bad_number(const TableScheme& rules, u32 number) {
    return Error{ErrorCode::invalid_argument, "Partition " + std::to_string(number) + " has no slot in the " +
                                                  to_string(rules.scheme()) + ": the numbers are 1 to " +
                                                  std::to_string(rules.max_number())};
}

/// The MBR rules: 32-bit sector numbers, four slots, and logical partitions behind extended boot records.
class MbrScheme final : public ExtendedScheme {
public:
    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<MbrScheme>(*this); }
    /// Gives mbr.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::mbr; }
    /// Allows 512 and 4096 bytes.
    [[nodiscard]] bool allows_sector_size(u32 sb) const noexcept override { return sb == 512 || sb == 4096; }
    /// Gives 4 primary partitions; with logical ones, more (3 primary, the extended, and up to 124 logical).
    [[nodiscard]] u32 max_partitions() const noexcept override { return 127; }
    /// Gives 130: logical partitions have the numbers 5 and up.
    [[nodiscard]] u32 max_number() const noexcept override { return 130; }

    /// Checks the slots and the chain, then the 32-bit limits and the type bytes.
    [[nodiscard]] Result<void> check(const PartitionLayout& layout) const override {
        if (auto base = ExtendedScheme::check(layout); !base.ok()) {
            return base;
        }
        for (const auto& e : layout.entries()) {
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
        }
        return {};
    }

    /// Gives the MBR, then an extended boot record for each logical partition.
    [[nodiscard]] Result<std::vector<TableWrite>> render(const PartitionLayout& layout,
                                                         const TableWriteOptions& options) const override {
        const u32 sb = layout.sector_bytes();
        std::array<std::optional<MbrPartition>, 4> slots{};
        for (const auto& e : layout.entries()) {
            if (!e.logical) {
                slots[e.number - 1] =
                    MbrPartition{e.mbr_type, e.bootable, static_cast<u32>(e.first), static_cast<u32>(e.sectors)};
            }
        }
        const auto chain = ExtendedScheme::chain(layout);
        if (!chain.records.empty()) {
            const auto free_slot = std::find_if(slots.begin(), slots.end(), [](const auto& s) { return !s; });
            *free_slot = MbrPartition{0x0F, false, static_cast<u32>(chain.first), static_cast<u32>(chain.sectors)};
        }
        const std::span<const u8> code =
            options.boot_code.empty() ? no_bios_boot_code() : std::span<const u8>(options.boot_code);
        auto mbr = mbr_sector(slots, code, layout.disk_signature());
        if (!mbr.ok()) {
            return mbr.error();
        }
        std::vector<TableWrite> writes;
        writes.push_back({0, padded(mbr.value(), sb)});
        for (const auto& r : chain.records) {
            std::array<std::optional<MbrPartition>, 4> ebr{};
            ebr[0] = MbrPartition{r.entry->mbr_type, r.entry->bootable, 1, static_cast<u32>(r.entry->sectors)};
            if (r.link_sectors != 0) {
                ebr[1] = MbrPartition{0x05, false, static_cast<u32>(r.link_offset), static_cast<u32>(r.link_sectors)};
            }
            auto sector = mbr_sector(ebr, {}, 0);
            if (!sector.ok()) {
                return sector.error();
            }
            writes.push_back({r.record * sb, padded(sector.value(), sb)});
        }
        if (options.clear_other && layout.disk_sectors() > 2) {
            // Zero the GPT headers so that no reader finds an old GPT behind the new MBR.
            const u64 array = gpt_array_sectors(sb);
            const bool lba1_free = std::none_of(layout.entries().begin(), layout.entries().end(),
                                                [](const LayoutEntry& e) { return e.first <= 1; }) &&
                                   (chain.records.empty() || chain.first > 1);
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

protected:
    /// Gives "MBR".
    [[nodiscard]] const char* label_name() const noexcept override { return "MBR"; }
};

/// The GPT rules: 128 entries of 128 bytes, a primary copy at the start and a backup copy at the end.
class GptScheme final : public TableScheme {
public:
    /// Gives a copy.
    [[nodiscard]] std::unique_ptr<TableScheme> clone() const override { return std::make_unique<GptScheme>(*this); }
    /// Gives gpt.
    [[nodiscard]] PartitionScheme scheme() const noexcept override { return PartitionScheme::gpt; }
    /// Allows 512 and 4096 bytes.
    [[nodiscard]] bool allows_sector_size(u32 sb) const noexcept override { return sb == 512 || sb == 4096; }

    /// Gives the sector after the primary array: 34 with 512-byte sectors, 6 with 4096-byte sectors.
    [[nodiscard]] u64 first_usable(const PartitionLayout& layout) const noexcept override {
        return 2 + gpt_array_sectors(layout.sector_bytes());
    }

    /// Gives the sector before the backup array.
    [[nodiscard]] u64 last_usable(const PartitionLayout& layout) const noexcept override {
        const u64 tail = 1 + gpt_array_sectors(layout.sector_bytes());
        return layout.disk_sectors() > tail ? layout.disk_sectors() - tail - 1 : 0;
    }

    /// Gives 128.
    [[nodiscard]] u32 max_partitions() const noexcept override { return kGptEntries; }

    /// Checks the numbers, the types and the names.
    [[nodiscard]] Result<void> check(const PartitionLayout& layout) const override {
        for (const auto& e : layout.entries()) {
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

    /// Gives the text of the type GUID.
    [[nodiscard]] std::string type_text(const LayoutEntry& entry) const override {
        return gpt_type_text(entry.type_guid);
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
            put_le64(h.data() + 40, first_usable(layout));
            put_le64(h.data() + 48, last_usable(layout));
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

}  // namespace

/// Gives sector 1.
u64 TableScheme::first_usable(const PartitionLayout& /*layout*/) const noexcept {
    return 1;
}

/// Gives the last sector that 32 bits give, at the end of the last whole cylinder for a scheme with cylinders.
u64 TableScheme::last_usable(const PartitionLayout& layout) const noexcept {
    u64 end = std::min<u64>(layout.disk_sectors(), 0xFFFFFFFFULL);
    const u64 cylinder = layout.cylinder_sectors();
    if (uses_cylinders() && cylinder != 0) {
        end = end / cylinder * cylinder;
        if (max_cylinders() != 0) {
            end = std::min(end, max_cylinders() * cylinder);
        }
    }
    return end == 0 ? 0 : end - 1;
}

/// Gives the first number that is not used and not reserved.
Result<u32> TableScheme::free_number(const std::vector<LayoutEntry>& entries, bool /*logical*/) const {
    std::set<u32> used;
    for (const auto& e : entries) {
        used.insert(e.number);
    }
    for (u32 n = 1; n <= max_number(); ++n) {
        if (!reserved_number(n) && used.count(n) == 0) {
            return n;
        }
    }
    return fail(ErrorCode::unsupported, std::string("The ") + to_string(scheme()) + " has no free entry");
}

/// Checks the numbers, the logical flags, the names and the count.
Result<void> TableScheme::check(const PartitionLayout& layout) const {
    const char* name = to_string(scheme());
    for (const auto& e : layout.entries()) {
        if (e.logical) {
            return fail(ErrorCode::invalid_argument, std::string("A ") + name + " has no logical partitions");
        }
        if (e.number < 1 || e.number > max_number() || reserved_number(e.number)) {
            return bad_number(*this, e.number);
        }
        if (max_name_bytes() != 0 && e.name.size() > max_name_bytes()) {
            return fail(ErrorCode::invalid_argument, "The name of partition " + std::to_string(e.number) +
                                                         " is longer than " + std::to_string(max_name_bytes()) +
                                                         " bytes");
        }
    }
    if (layout.entries().size() > max_partitions()) {
        return fail(ErrorCode::invalid_argument,
                    std::string("The ") + name + " has room for " + std::to_string(max_partitions()) + " partitions");
    }
    return {};
}

/// Fills the GPT type and the MBR type from each other.
void TableScheme::fill_type(LayoutEntry& entry) const {
    fill_mbr_and_gpt_types(entry);
}

/// Gives the text of the MBR type byte.
std::string TableScheme::type_text(const LayoutEntry& entry) const {
    return mbr_type_text(entry.mbr_type);
}

/// Fills the GPT type from the MBR type, then the MBR type from the GPT type.
void fill_mbr_and_gpt_types(LayoutEntry& entry) {
    if (zero_guid(entry.type_guid)) {
        entry.type_guid = gpt_type_of_mbr_type(entry.mbr_type == 0 ? 0x07 : entry.mbr_type);
    }
    if (entry.mbr_type == 0) {
        entry.mbr_type = mbr_type_of_gpt_type(entry.type_guid);
        if (entry.mbr_type == 0) {
            entry.mbr_type = 0x07;
        }
    }
}

/// Tells if the type number or the type text is set.
bool LabelTypeTable::has_own(const LayoutEntry& entry) const noexcept {
    return by_id_ ? !entry.type_id.empty() : entry.type_code != 0;
}

/// Looks for the first row with the text or the number.
const LabelType* LabelTypeTable::find(const LayoutEntry& entry, u32 key) const noexcept {
    for (const auto& row : rows_) {
        if (by_id_ ? row.id == entry.type_id : row.code == key) {
            return &row;
        }
    }
    return nullptr;
}

/// Looks for the first row with the MBR type.
const LabelType* LabelTypeTable::find_mbr(u8 mbr_type) const noexcept {
    if (mbr_type == 0) {
        return nullptr;
    }
    for (const auto& row : rows_) {
        if (row.mbr_type == mbr_type) {
            return &row;
        }
    }
    return nullptr;
}

/// Fills the MBR type from the type of the label, then the other types.
void LabelTypeTable::fill(LayoutEntry& entry, u32 key) const {
    if (has_own(entry) && entry.mbr_type == 0 && zero_guid(entry.type_guid)) {
        if (const auto* row = find(entry, key); row != nullptr && row->mbr_type != 0) {
            entry.mbr_type = row->mbr_type;
        }
    }
    fill_mbr_and_gpt_types(entry);
    if (!has_own(entry)) {
        const auto* found = find_mbr(entry.mbr_type);
        const LabelType& row = found != nullptr ? *found : rows_.front();
        if (by_id_) {
            entry.type_id = std::string(row.id);
        } else {
            entry.type_code = row.code;
        }
    }
}

/// Gives the type text, or the number in hexadecimal.
std::string LabelTypeTable::unknown_text(const LayoutEntry& entry) const {
    if (by_id_) {
        return entry.type_id;
    }
    std::array<char, 24> text{};
    std::snprintf(text.data(), text.size(), "Type %02Xh", entry.type_code);
    return text.data();
}

/// Gives the first free primary slot, then an ICD number, or the next logical number.
Result<u32> ExtendedScheme::free_number(const std::vector<LayoutEntry>& entries, bool logical) const {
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
    if (primary < slots) {
        for (u32 n = 1; n <= 4; ++n) {
            if (used.count(n) == 0) {
                return n;
            }
        }
    }
    if (!any_logical) {
        for (u32 n = 5; n <= extra_primary_numbers(); ++n) {
            if (used.count(n) == 0) {
                return n;
            }
        }
    }
    return fail(ErrorCode::unsupported, std::string("The ") + label_name() +
                                            " has no free primary slot: add a logical partition, or convert the "
                                            "table to GPT");
}

/// Checks the numbers, the slots, the order of the logical partitions and their record sectors.
Result<void> ExtendedScheme::check(const PartitionLayout& layout) const {
    const auto& entries = layout.entries();
    u32 primary = 0;
    bool extra = false;
    std::vector<const LayoutEntry*> logical;
    for (const auto& e : entries) {
        if (e.logical) {
            if (e.number < 5) {
                return fail(ErrorCode::invalid_argument, "A logical partition has a number of 5 or more");
            }
            logical.push_back(&e);
        } else {
            if (e.number < 1 || e.number > extra_primary_numbers()) {
                return fail(ErrorCode::invalid_argument,
                            "A primary partition has a number from 1 to " + std::to_string(extra_primary_numbers()));
            }
            if (e.number > 4) {
                extra = true;
            } else {
                ++primary;
            }
        }
    }
    if (extra && !logical.empty()) {
        return fail(ErrorCode::invalid_argument,
                    std::string("A ") + label_name() + " has ICD partitions or logical partitions, not both");
    }
    if (primary + (logical.empty() ? 0 : 1) > 4) {
        return fail(ErrorCode::invalid_argument, std::string("The ") + label_name() +
                                                     " has four slots: the primary partitions and the extended "
                                                     "partition do not fit");
    }
    if (logical.empty()) {
        return {};
    }
    // The logical partitions are one run in the extended partition, each with its record in the sector before it,
    // and no primary partition in the run.
    const u64 run_first = logical.front()->first - 1;
    const u64 run_end = logical.back()->end();
    for (usize i = 0; i < logical.size(); ++i) {
        const u64 record = logical[i]->first - 1;
        if (logical[i]->first < 2) {
            return fail(ErrorCode::invalid_argument, "A logical partition needs a free sector before it");
        }
        if (i > 0 && record < logical[i - 1]->end()) {
            return fail(ErrorCode::invalid_argument, "Logical partition " + std::to_string(logical[i]->number) +
                                                         " needs a free sector before it for its extended record");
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
            return fail(ErrorCode::invalid_argument,
                        "Primary partition " + std::to_string(e.number) + " overlaps the first extended record");
        }
    }
    return {};
}

/// Collects the logical entries (in the order of the disk) and links each record to the next one.
LogicalChain ExtendedScheme::chain(const PartitionLayout& layout) {
    LogicalChain out;
    std::vector<const LayoutEntry*> logical;
    for (const auto& e : layout.entries()) {
        if (e.logical) {
            logical.push_back(&e);
        }
    }
    if (logical.empty()) {
        return out;
    }
    out.first = logical.front()->first - 1;
    out.sectors = logical.back()->end() - out.first;
    for (usize i = 0; i < logical.size(); ++i) {
        ChainRecord r;
        r.record = logical[i]->first - 1;
        r.entry = logical[i];
        if (i + 1 < logical.size()) {
            const u64 next = logical[i + 1]->first - 1;
            r.link_offset = next - out.first;
            r.link_sectors = logical[i + 1]->end() - next;
        }
        out.records.push_back(r);
    }
    return out;
}

/// Makes the subclass of the scheme.
std::unique_ptr<TableScheme> make_table_scheme(PartitionScheme scheme) {
    switch (scheme) {
        case PartitionScheme::mbr: return std::make_unique<MbrScheme>();
        case PartitionScheme::gpt: return std::make_unique<GptScheme>();
        case PartitionScheme::apple: return make_apple_scheme();
        case PartitionScheme::bsd: return make_bsd_scheme();
        case PartitionScheme::sun: return make_sun_scheme();
        case PartitionScheme::sgi: return make_sgi_scheme();
        case PartitionScheme::amiga: return make_amiga_scheme();
        case PartitionScheme::atari: return make_atari_scheme();
        case PartitionScheme::pc98: return make_pc98_scheme();
        case PartitionScheme::none: break;
    }
    return nullptr;
}

/// Takes the first geometry of the list that the label keeps with few enough cylinders.
std::pair<u32, u32> default_geometry(const TableScheme& rules, u64 disk_sectors) noexcept {
    std::pair<u32, u32> best{0, 0};
    for (const auto& [heads, sectors] : kGeometries) {
        if (heads > rules.max_heads() || sectors > rules.max_track_sectors()) {
            continue;
        }
        best = {heads, sectors};
        if (rules.max_cylinders() == 0 || disk_sectors / (u64{heads} * sectors) <= rules.max_cylinders()) {
            return best;
        }
    }
    return best.first != 0 ? best : std::pair<u32, u32>{1, 1};
}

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
    : scheme_(scheme), disk_sectors_(disk_sectors), sector_bytes_(sector_bytes), rules_(make_table_scheme(scheme)) {}

/// Copies the layout and its rules.
PartitionLayout::PartitionLayout(const PartitionLayout& other)
    : scheme_(other.scheme_),
      disk_sectors_(other.disk_sectors_),
      sector_bytes_(other.sector_bytes_),
      rules_(other.rules_->clone()),
      disk_signature_(other.disk_signature_),
      disk_guid_(other.disk_guid_),
      heads_(other.heads_),
      track_sectors_(other.track_sectors_),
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

/// Checks the scheme, the sector size and the size, gives a geometry to a scheme with cylinders, then makes the
/// empty table.
Result<PartitionLayout> PartitionLayout::make(PartitionScheme scheme, u64 disk_bytes, u32 sector_bytes) {
    if (scheme == PartitionScheme::none) {
        return fail(ErrorCode::invalid_argument, "Choose a scheme for the new partition table");
    }
    PartitionLayout layout(scheme, sector_bytes == 0 ? 0 : disk_bytes / sector_bytes, sector_bytes);
    if (!layout.rules_->allows_sector_size(sector_bytes)) {
        return fail(ErrorCode::invalid_argument, std::string("A ") + to_string(scheme) + " does not allow sectors of " +
                                                     std::to_string(sector_bytes) + " bytes");
    }
    if (layout.rules_->uses_cylinders()) {
        const auto [heads, sectors] = default_geometry(*layout.rules_, layout.disk_sectors_);
        layout.heads_ = heads;
        layout.track_sectors_ = sectors;
    }
    if (layout.last_usable() < layout.first_usable() + layout.alignment()) {
        return fail(ErrorCode::invalid_argument, "The disk is too small for a partition table and a partition");
    }
    return layout;
}

/// Copies the partitions of the table into entries, then checks them.
Result<PartitionLayout> PartitionLayout::from_table(const PartitionTable& table, u64 disk_bytes, u32 sector_bytes) {
    if (table.scheme == PartitionScheme::none) {
        return fail(ErrorCode::unsupported, "The disk has no partition table");
    }
    const bool own_sectors = table.scheme == PartitionScheme::gpt || table.scheme == PartitionScheme::apple;
    const u32 sb = own_sectors ? table.sector_bytes : sector_bytes;
    auto made = make(table.scheme, disk_bytes, sb);
    if (!made.ok()) {
        return made.error();
    }
    PartitionLayout layout = std::move(made).value();
    layout.rules_->adopt(table);
    layout.disk_signature_ = table.disk_signature;
    layout.disk_guid_ = table.disk_guid;
    if (layout.rules_->uses_cylinders() && table.heads != 0 && table.track_sectors != 0) {
        if (table.heads > layout.rules_->max_heads() || table.track_sectors > layout.rules_->max_track_sectors()) {
            return fail(ErrorCode::invalid_argument, "The geometry of the label is too large for its scheme");
        }
        layout.heads_ = table.heads;
        layout.track_sectors_ = table.track_sectors;
    }
    for (const auto& p : table.partitions) {
        if (p.reserved) {
            continue;
        }
        // The entry is made in place; a local entry moved into the list gives a false GCC 13 maybe-uninitialized
        // warning at -O3.
        LayoutEntry& e = layout.entries_.emplace_back();
        e.number = p.number;
        e.first = p.offset / sb;
        e.sectors = p.bytes / sb;
        e.mbr_type = p.mbr_type;
        e.logical = p.logical || (table.scheme == PartitionScheme::mbr && p.number >= 5);
        e.bootable = p.bootable;
        e.type_guid = p.type_guid;
        e.guid = p.guid;
        e.attributes = p.attributes;
        e.name = p.name;
        e.type_code = p.type_code;
        e.type_id = p.type_id;
        layout.rules_->fill_type(e);
    }
    layout.sort_entries();
    if (auto valid = layout.validate(); !valid.ok()) {
        return valid.error();
    }
    return layout;
}

/// Asks the rules.
u64 PartitionLayout::first_usable() const noexcept {
    return rules_->first_usable(*this);
}

/// Asks the rules.
u64 PartitionLayout::last_usable() const noexcept {
    return rules_->last_usable(*this);
}

/// Asks the rules.
u32 PartitionLayout::max_partitions() const noexcept {
    return rules_->max_partitions();
}

/// Checks the limits of the label, then checks the entries with the new geometry on a copy.
Result<void> PartitionLayout::set_geometry(u32 heads, u32 track_sectors) {
    if (!rules_->uses_cylinders()) {
        return fail(ErrorCode::unsupported, std::string("A ") + to_string(scheme_) + " has no geometry");
    }
    if (heads == 0 || track_sectors == 0 || heads > rules_->max_heads() ||
        track_sectors > rules_->max_track_sectors()) {
        return fail(ErrorCode::invalid_argument,
                    "The " + std::string(to_string(scheme_)) + " keeps 1 to " + std::to_string(rules_->max_heads()) +
                        " heads and 1 to " + std::to_string(rules_->max_track_sectors()) + " sectors in a track");
    }
    PartitionLayout next(*this);
    next.heads_ = heads;
    next.track_sectors_ = track_sectors;
    if (next.last_usable() < next.first_usable()) {
        return fail(ErrorCode::invalid_argument, "The geometry leaves no usable sectors");
    }
    if (auto valid = next.validate(); !valid.ok()) {
        return valid;
    }
    *this = std::move(next);
    return {};
}

/// Gives 1 MiB, or one cylinder when a cylinder is not a part of 1 MiB.
u64 PartitionLayout::alignment() const noexcept {
    const u64 mib = std::max<u64>(1, align_bytes / sector_bytes_);
    const u64 cylinder = cylinder_sectors();
    if (!rules_->uses_cylinders() || cylinder == 0 || mib % cylinder == 0) {
        return mib;
    }
    return cylinder;
}

/// Asks the rules.
std::string PartitionLayout::type_text(const LayoutEntry& entry) const {
    return rules_->type_text(entry);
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

/// Gives the gaps between the entries, with each start rounded up to the alignment (and each end down to a whole
/// cylinder when the scheme needs it).
std::vector<std::pair<u64, u64>> PartitionLayout::free_ranges() const {
    const u64 align = alignment();
    const u64 cylinder = rules_->whole_cylinder_ends() ? cylinder_sectors() : 0;
    std::vector<std::pair<u64, u64>> out;
    // Sector 0 holds the label of each scheme, also when the label lets a partition start there.
    u64 cursor = std::max<u64>(first_usable(), 1);
    const auto add = [&](u64 from, u64 to) {
        const u64 start = (from + align - 1) / align * align;
        if (cylinder != 0) {
            to = to / cylinder * cylinder;
        }
        if (to > start && to - start >= align) {
            out.emplace_back(start, to);
        }
    };
    for (const auto& e : entries_) {
        // A logical partition needs the sector before it for its record.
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
    if (!rules_->has_logical()) {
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
    const u64 align = alignment();
    const u64 cylinder = rules_->whole_cylinder_ends() ? cylinder_sectors() : 0;
    if (cylinder != 0 && entry.sectors % cylinder != 0) {
        entry.sectors += cylinder - entry.sectors % cylinder;  // Whole cylinders.
    }
    if (entry.first == 0) {
        // A logical partition starts one aligned step later, so that its record has the sector before it.
        const u64 skip = entry.logical ? align : 0;
        const auto ranges = free_ranges();
        const auto it = std::find_if(ranges.begin(), ranges.end(), [&](const auto& r) {
            const u64 start = r.first + skip;
            return start < r.second && (entry.sectors == 0 || r.second - start >= entry.sectors);
        });
        if (it == ranges.end()) {
            return fail(ErrorCode::invalid_argument, "The disk has no free range for the partition");
        }
        entry.first = it->first + skip;
        if (entry.sectors == 0) {
            // All of the range, with its end on the alignment when the range has one.
            const u64 end = it->second / align * align > entry.first ? it->second / align * align : it->second;
            entry.sectors = end - entry.first;
        }
    }
    rules_->fill_type(entry);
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

/// Changes the size on a copy (to whole cylinders when the scheme needs it), checks the copy, and keeps it.
Result<void> PartitionLayout::resize(u32 number, u64 sectors) {
    const LayoutEntry* found = find(number);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "The table has no partition " + std::to_string(number));
    }
    LayoutEntry changed = *found;
    changed.sectors = sectors;
    const u64 cylinder = rules_->whole_cylinder_ends() ? cylinder_sectors() : 0;
    if (cylinder != 0 && changed.sectors % cylinder != 0) {
        changed.sectors += cylinder - changed.sectors % cylinder;
    }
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

/// Copies the fields other than the number and the place, fills the types, checks the result, and keeps it.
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
    rules_->fill_type(changed);
    PartitionLayout next(*this);
    *next.entry(number) = changed;
    if (auto valid = next.validate(); !valid.ok()) {
        return valid;
    }
    *this = std::move(next);
    return {};
}

/// Checks each range, the cylinders and the numbers, then the neighbours in the order of the disk (the entries are
/// sorted, so an overlap is always between neighbours), then the rules of the scheme.
Result<void> PartitionLayout::validate() const {
    std::set<u32> numbers;
    const u64 cylinder = cylinder_sectors();
    const u64 first = first_usable();
    const u64 last = last_usable();
    const bool starts = rules_->uses_cylinders() && cylinder != 0;
    const bool ends = rules_->whole_cylinder_ends() && cylinder != 0;
    for (usize i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[i];
        if (!numbers.insert(e.number).second) {
            return fail(ErrorCode::invalid_argument, "Two partitions have the number " + std::to_string(e.number));
        }
        if (e.sectors == 0) {
            return fail(ErrorCode::invalid_argument, "A partition has one sector at least");
        }
        if (e.first < first || e.end() - 1 > last || e.end() < e.first) {
            return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(e.number) +
                                                         " is outside the usable sectors " + std::to_string(first) +
                                                         " to " + std::to_string(last));
        }
        if (i > 0 && e.first < entries_[i - 1].end()) {
            return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(e.number) + " overlaps partition " +
                                                         std::to_string(entries_[i - 1].number));
        }
        if (starts && e.first % cylinder != 0) {
            return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(e.number) +
                                                         " does not start on a cylinder of " +
                                                         std::to_string(cylinder) + " sectors");
        }
        if (ends && e.end() % cylinder != 0) {
            return fail(ErrorCode::invalid_argument, "Partition " + std::to_string(e.number) +
                                                         " does not end on a cylinder of " + std::to_string(cylinder) +
                                                         " sectors");
        }
    }
    return rules_->check(*this);
}

/// Copies the entries into a layout of the other scheme, with the types and the numbers of the other scheme.
Result<PartitionLayout> PartitionLayout::converted(PartitionScheme to) const {
    auto made = make(to, disk_sectors_ * sector_bytes_, sector_bytes_);
    if (!made.ok()) {
        return made.error();
    }
    PartitionLayout out = std::move(made).value();
    out.disk_signature_ = disk_signature_;
    out.disk_guid_ = disk_guid_;
    const auto& rules = *out.rules_;
    if (rules.uses_cylinders() && heads_ != 0 && heads_ <= rules.max_heads() &&
        track_sectors_ <= rules.max_track_sectors()) {
        out.heads_ = heads_;  // Keep the geometry of a label with cylinders when the new label can keep it.
        out.track_sectors_ = track_sectors_;
    }
    const bool all_primary = entries_.size() <= 4;
    u32 number = 1;
    for (const auto& source : entries_) {
        LayoutEntry e = source;
        if (to != scheme_) {
            e.type_code = 0;
            e.type_id.clear();
        }
        if (rules.max_name_bytes() != 0 && e.name.size() > rules.max_name_bytes()) {
            e.name.resize(rules.max_name_bytes());
        }
        if (rules.has_logical()) {
            e.logical = !all_primary && number > 3;
            e.number = e.logical ? 5 + (number - 4) : number;
            ++number;
            if (to == PartitionScheme::mbr) {
                // The MBR type of the GPT type wins, as a GPT keeps the MBR type only for a later conversion.
                const u8 mbr = mbr_type_of_gpt_type(e.type_guid);
                e.mbr_type = mbr != 0 ? mbr : (e.mbr_type != 0 ? e.mbr_type : u8{0x07});
            }
        } else {
            e.logical = false;
            auto free = rules.free_number(out.entries_, false);
            if (!free.ok()) {
                return free.error();
            }
            e.number = free.value();
        }
        rules.fill_type(e);
        out.entries_.push_back(std::move(e));
    }
    out.sort_entries();
    if (auto valid = out.validate(); !valid.ok()) {
        return valid.error();
    }
    return out;
}

/// Asks the rules of the scheme of the layout for the sectors.
Result<std::vector<TableWrite>> render_partition_layout(const PartitionLayout& layout,
                                                        const TableWriteOptions& options) {
    if (auto valid = layout.validate(); !valid.ok()) {
        return valid.error();
    }
    if (options.boot_code.size() > 440) {
        return fail(ErrorCode::invalid_argument, "The boot code of an MBR has 440 bytes at most");
    }
    return TableScheme::of(layout).render(layout, options);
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
