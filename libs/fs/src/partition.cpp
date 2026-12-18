// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/partition.hpp"

#include "le_bytes.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace dc::fs {

namespace {

/// The largest number of logical partitions that the reader follows in an extended partition chain.
constexpr usize kMaxLogical = 128;
/// The largest GPT entry array that the reader reads (bytes).
constexpr u64 kMaxGptArray = 1U << 20U;
/// The largest number of Apple partition map entries that the reader reads.
constexpr u32 kMaxAppleEntries = 256;

using detail::be16;
using detail::be32;
using detail::le16;
using detail::le32;
using detail::le64;

/// Gives the bytes of the source, or nothing past its end.
u64 source_bytes(const BlockSource& source) noexcept {
    return source.block_count() * source.block_size();
}

/// Reads bytes at an offset. A range past the end of the source gives invalid_argument.
Result<std::vector<u8>> read_at(BlockSource& source, u64 offset, usize size) {
    if (offset > source_bytes(source) || size > source_bytes(source) - offset) {
        return fail(ErrorCode::invalid_argument, "The range is past the end of the source");
    }
    std::vector<u8> out(size);
    auto r = source.read_bytes(offset, out);
    if (!r.ok()) {
        return r.error();
    }
    return out;
}

/// Converts UTF-16LE code units (up to the first zero) to UTF-8.
std::string utf16le_to_utf8(const u8* p, usize units) {
    std::string out;
    for (usize i = 0; i < units; ++i) {
        u32 c = le16(p + i * 2);
        if (c == 0) {
            break;
        }
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units) {
            const u32 low = le16(p + (i + 1) * 2);
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10U) + (low - 0xDC00);
                ++i;
            }
        }
        if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;  // A lone surrogate.
        }
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6U)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3FU)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12U)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18U)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3FU)));
        }
    }
    return out;
}

/// Gives the text of a fixed field of 8-bit characters, up to the first zero, without the spaces at the end.
std::string fixed_text(const u8* p, usize size) {
    std::string out;
    for (usize i = 0; i < size && p[i] != 0; ++i) {
        out.push_back(p[i] >= 0x20 && p[i] < 0x7F ? static_cast<char>(p[i]) : '?');
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Gives the short text of an MBR type byte.
std::string mbr_type_name(u8 type) {
    switch (type) {
        case 0x01: return "FAT12";
        case 0x04: return "FAT16 (< 32 MB)";
        case 0x05: return "Extended";
        case 0x06: return "FAT16";
        case 0x07: return "NTFS or exFAT";
        case 0x0B: return "FAT32";
        case 0x0C: return "FAT32 (LBA)";
        case 0x0E: return "FAT16 (LBA)";
        case 0x0F: return "Extended (LBA)";
        case 0x11: return "Hidden FAT12";
        case 0x12: return "Diagnostics";
        case 0x14: return "Hidden FAT16 (< 32 MB)";
        case 0x16: return "Hidden FAT16";
        case 0x17: return "Hidden NTFS or exFAT";
        case 0x1B: return "Hidden FAT32";
        case 0x1C: return "Hidden FAT32 (LBA)";
        case 0x1E: return "Hidden FAT16 (LBA)";
        case 0x27: return "Windows recovery";
        case 0x42: return "Windows dynamic disk";
        case 0x82: return "Linux swap or Solaris";
        case 0x83: return "Linux";
        case 0x85: return "Linux extended";
        case 0x8E: return "Linux LVM";
        case 0xA5: return "FreeBSD";
        case 0xA6: return "OpenBSD";
        case 0xA8: return "Apple UFS";
        case 0xA9: return "NetBSD";
        case 0xAB: return "Apple boot";
        case 0xAF: return "Apple HFS or HFS+";
        case 0xBE: return "Solaris boot";
        case 0xBF: return "Solaris";
        case 0xEE: return "GPT protective";
        case 0xEF: return "EFI system";
        case 0xFB: return "VMware VMFS";
        case 0xFD: return "Linux RAID";
        default: break;
    }
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "Type %02Xh", type);
    return text.data();
}

/// Tells if an MBR type byte is an extended partition.
bool is_extended(u8 type) noexcept {
    return type == 0x05 || type == 0x0F || type == 0x85;
}

/// Gives the short text of a GPT partition type GUID.
std::string gpt_type_name(const std::array<u8, 16>& guid) {
    static constexpr std::pair<std::string_view, std::string_view> kTypes[] = {
        {"C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EFI system"},
        {"21686148-6449-6E6F-744E-656564454649", "BIOS boot"},
        {"E3C9E316-0B5C-4DB8-817D-F92DF00215AE", "Microsoft reserved"},
        {"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "Microsoft basic data"},
        {"5808C8AA-7E8F-42E0-85D2-E1E90434CFB3", "Windows LDM metadata"},
        {"AF9B60A0-1431-4F62-BC68-3311714A69AD", "Windows LDM data"},
        {"DE94BBA4-06D1-4D40-A16A-BFD50179D6AC", "Windows recovery"},
        {"E75CAF8F-F680-4CEE-AFA3-B001E56EFC2D", "Windows Storage Spaces"},
        {"0FC63DAF-8483-4772-8E79-3D69D8477DE4", "Linux file system"},
        {"0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "Linux swap"},
        {"E6D6D379-F507-44C2-A23C-238F2A3DF928", "Linux LVM"},
        {"A19D880F-05FC-4D3B-A006-743F0F84911E", "Linux RAID"},
        {"4F68BCE3-E8CD-4DB1-96E7-FBCAF984B709", "Linux root (x86-64)"},
        {"933AC7E1-2EB4-4F13-B844-0E14E2AEF915", "Linux home"},
        {"BC13C2FF-59E6-4262-A352-B275FD6F7172", "Linux extended boot"},
        {"48465300-0000-11AA-AA11-00306543ECAC", "Apple HFS+"},
        {"7C3457EF-0000-11AA-AA11-00306543ECAC", "Apple APFS"},
        {"426F6F74-0000-11AA-AA11-00306543ECAC", "Apple boot"},
        {"52414944-0000-11AA-AA11-00306543ECAC", "Apple RAID"},
        {"55465300-0000-11AA-AA11-00306543ECAC", "Apple UFS"},
        {"516E7CB4-6ECF-11D6-8FF8-00022D09712B", "FreeBSD data"},
        {"516E7CBA-6ECF-11D6-8FF8-00022D09712B", "FreeBSD ZFS"},
        {"6A898CC3-1DD2-11B2-99A6-080020736631", "ZFS"},
        {"AA31E02A-400F-11DB-9590-000C2911D1B8", "VMware VMFS"},
    };
    const auto text = guid_text(guid);
    for (const auto& [id, name] : kTypes) {
        if (text == id) {
            return std::string(name);
        }
    }
    return text;
}

/// Adds a partition when it starts inside the source, and cuts it at the end of the source.
void add_partition(PartitionTable& table, Partition p, u64 total) {
    if (p.bytes == 0 || p.offset >= total) {
        return;
    }
    p.bytes = std::min(p.bytes, total - p.offset);
    table.partitions.push_back(std::move(p));
}

/// Tells if the 16 bytes of an MBR entry make sense: the flag is 00h or 80h, and an entry with a type has sectors.
bool entry_valid(const u8* e) noexcept {
    if (e[0] != 0x00 && e[0] != 0x80) {
        return false;
    }
    const u8 type = e[4];
    if (type == 0) {
        return le32(e + 8) == 0 && le32(e + 12) == 0;
    }
    return le32(e + 12) != 0 && le32(e + 8) != 0;
}

/// Tells if a sector with 55h AAh at its end has a valid partition table: each entry is valid, one entry at least
/// has a type, and the entries do not overlap. A FAT or NTFS boot sector has code and BPB bytes there, which almost
/// never pass.
bool mbr_valid(const std::vector<u8>& s) noexcept {
    if (s.size() < 512 || s[510] != 0x55 || s[511] != 0xAA) {
        return false;
    }
    std::vector<std::pair<u64, u64>> ranges;
    for (int i = 0; i < 4; ++i) {
        const u8* e = s.data() + 446 + i * 16;
        if (!entry_valid(e)) {
            return false;
        }
        if (e[4] != 0) {
            ranges.emplace_back(le32(e + 8), static_cast<u64>(le32(e + 8)) + le32(e + 12));
        }
    }
    if (ranges.empty()) {
        return false;
    }
    std::sort(ranges.begin(), ranges.end());
    for (usize i = 1; i < ranges.size(); ++i) {
        if (ranges[i].first < ranges[i - 1].second) {
            return false;
        }
    }
    return true;
}

/// Reads the logical partitions of an extended partition: a chain of extended boot records. Each record has the
/// logical partition (relative to the record) and the link to the next record (relative to the extended partition).
Result<void> read_logical(BlockSource& source, PartitionTable& table, u64 extended_first, u64 extended_sectors) {
    const u64 total = source_bytes(source);
    std::set<u64> seen;
    u64 record = extended_first;
    u32 number = 5;
    for (usize n = 0; n < kMaxLogical; ++n) {
        if (!seen.insert(record).second || record * 512 + 512 > total) {
            break;
        }
        auto s = read_at(source, record * 512, 512);
        if (!s.ok()) {
            return s.error();
        }
        const auto& b = s.value();
        if (b[510] != 0x55 || b[511] != 0xAA) {
            break;
        }
        const u8* first = b.data() + 446;
        const u8* link = b.data() + 446 + 16;
        if (first[4] != 0 && !is_extended(first[4]) && le32(first + 12) != 0) {
            Partition p;
            p.number = number++;
            p.mbr_type = first[4];
            p.bootable = first[0] == 0x80;
            p.offset = (record + le32(first + 8)) * 512;
            p.bytes = static_cast<u64>(le32(first + 12)) * 512;
            p.type = mbr_type_name(p.mbr_type);
            add_partition(table, std::move(p), total);
        }
        if (!is_extended(link[4]) || le32(link + 8) == 0 || le32(link + 8) >= extended_sectors) {
            break;
        }
        record = extended_first + le32(link + 8);
    }
    return {};
}

/// Reads an MBR table: the four primary entries and the logical partitions of the extended ones.
Result<PartitionTable> read_mbr(BlockSource& source, const std::vector<u8>& sector) {
    PartitionTable table;
    table.scheme = PartitionScheme::mbr;
    table.disk_signature = le32(sector.data() + 440);
    const u64 total = source_bytes(source);
    for (u32 i = 0; i < 4; ++i) {
        const u8* e = sector.data() + 446 + i * 16;
        const u8 type = e[4];
        if (type == 0) {
            continue;
        }
        if (is_extended(type)) {
            auto r = read_logical(source, table, le32(e + 8), le32(e + 12));
            if (!r.ok()) {
                return r.error();
            }
            continue;
        }
        Partition p;
        p.number = i + 1;
        p.mbr_type = type;
        p.bootable = e[0] == 0x80;
        p.offset = static_cast<u64>(le32(e + 8)) * 512;
        p.bytes = static_cast<u64>(le32(e + 12)) * 512;
        p.type = mbr_type_name(type);
        add_partition(table, std::move(p), total);
    }
    // The logical partitions come after the primary ones in the list.
    std::stable_sort(table.partitions.begin(), table.partitions.end(),
                     [](const Partition& a, const Partition& b) { return a.number < b.number; });
    return table;
}

/// Reads and checks a GPT header at a sector, and its entry array. Gives nothing when the header or the array is
/// not valid.
Result<std::optional<PartitionTable>> read_gpt_at(BlockSource& source, u32 sector_bytes, u64 lba) {
    const u64 total = source_bytes(source);
    if (lba * sector_bytes + 512 > total) {
        return std::optional<PartitionTable>{};
    }
    auto h = read_at(source, lba * sector_bytes, 512);
    if (!h.ok()) {
        return h.error();
    }
    auto header = std::move(h).value();
    if (std::memcmp(header.data(), "EFI PART", 8) != 0) {
        return std::optional<PartitionTable>{};
    }
    const u32 header_size = le32(header.data() + 12);
    if (header_size < 92 || header_size > 512) {
        return std::optional<PartitionTable>{};
    }
    const u32 stored = le32(header.data() + 16);
    std::vector<u8> copy(header.begin(), header.begin() + static_cast<std::ptrdiff_t>(header_size));
    std::fill(copy.begin() + 16, copy.begin() + 20, u8{0});
    if (gpt_crc32(copy) != stored || le64(header.data() + 24) != lba) {
        return std::optional<PartitionTable>{};
    }
    const u64 entries_lba = le64(header.data() + 72);
    const u32 count = le32(header.data() + 80);
    const u32 entry_size = le32(header.data() + 84);
    if (entry_size < 128 || entry_size % 8 != 0 || static_cast<u64>(count) * entry_size > kMaxGptArray) {
        return std::optional<PartitionTable>{};
    }
    const u64 array_bytes = static_cast<u64>(count) * entry_size;
    if (entries_lba > total / sector_bytes || array_bytes > total - entries_lba * sector_bytes) {
        return std::optional<PartitionTable>{};
    }
    auto a = read_at(source, entries_lba * sector_bytes, static_cast<usize>(array_bytes));
    if (!a.ok()) {
        return a.error();
    }
    const auto& entries = a.value();
    if (gpt_crc32(entries) != le32(header.data() + 88)) {
        return std::optional<PartitionTable>{};
    }
    PartitionTable table;
    table.scheme = PartitionScheme::gpt;
    table.sector_bytes = sector_bytes;
    std::memcpy(table.disk_guid.data(), header.data() + 56, 16);
    for (u32 i = 0; i < count; ++i) {
        const u8* e = entries.data() + static_cast<usize>(i) * entry_size;
        Partition p;
        std::memcpy(p.type_guid.data(), e, 16);
        if (std::all_of(p.type_guid.begin(), p.type_guid.end(), [](u8 b) { return b == 0; })) {
            continue;
        }
        std::memcpy(p.guid.data(), e + 16, 16);
        const u64 first = le64(e + 32);
        const u64 last = le64(e + 40);
        if (last < first || first > total / sector_bytes) {
            continue;
        }
        p.number = i + 1;
        p.offset = first * sector_bytes;
        p.bytes = (last - first + 1) > (total / sector_bytes) ? total : (last - first + 1) * sector_bytes;
        p.attributes = le64(e + 48);
        p.bootable = (p.attributes & 4U) != 0;
        p.name = utf16le_to_utf8(e + 56, std::min<usize>(36, (entry_size - 56) / 2));
        p.type = gpt_type_name(p.type_guid);
        add_partition(table, std::move(p), total);
    }
    return std::optional<PartitionTable>{std::move(table)};
}

/// Reads a GPT with sectors of 512 or 4096 bytes: the primary header at LBA 1, else the backup header in the last
/// sector.
Result<std::optional<PartitionTable>> read_gpt(BlockSource& source) {
    const u64 total = source_bytes(source);
    for (const u32 sector_bytes : {512U, 4096U}) {
        auto primary = read_gpt_at(source, sector_bytes, 1);
        if (!primary.ok() || primary.value().has_value()) {
            return primary;
        }
    }
    for (const u32 sector_bytes : {512U, 4096U}) {
        if (total < sector_bytes * 2ULL) {
            continue;
        }
        auto backup = read_gpt_at(source, sector_bytes, total / sector_bytes - 1);
        if (!backup.ok()) {
            return backup;
        }
        if (backup.value().has_value()) {
            backup.value()->backup_gpt = true;
            return backup;
        }
    }
    return std::optional<PartitionTable>{};
}

/// Reads an Apple partition map: the driver descriptor map in block 0 gives the block size, and the map entries
/// ("PM") start at block 1.
Result<std::optional<PartitionTable>> read_apple(BlockSource& source, const std::vector<u8>& block0) {
    if (block0[0] != 'E' || block0[1] != 'R') {
        return std::optional<PartitionTable>{};
    }
    u32 block = be16(block0.data() + 2);
    if (block != 512 && block != 1024 && block != 2048 && block != 4096) {
        block = 512;
    }
    const u64 total = source_bytes(source);
    PartitionTable table;
    table.scheme = PartitionScheme::apple;
    table.sector_bytes = block;
    u32 entries = 1;
    for (u32 i = 1; i <= entries && i <= kMaxAppleEntries; ++i) {
        if (static_cast<u64>(i) * block + 512 > total) {
            break;
        }
        auto e = read_at(source, static_cast<u64>(i) * block, 512);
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
        p.type = fixed_text(b.data() + 48, 32);
        if (p.type == "Apple_Free" || p.type == "Apple_Void") {
            continue;
        }
        add_partition(table, std::move(p), total);
    }
    if (table.partitions.empty()) {
        return std::optional<PartitionTable>{};
    }
    return std::optional<PartitionTable>{std::move(table)};
}

/// A source of 512-byte blocks over a byte range of a parent source.
class ByteRangeSource final : public BlockSource {
public:
    /// Keeps the parent and the range.
    ByteRangeSource(BlockSource& parent, u64 offset, u64 bytes) noexcept
        : parent_(parent), offset_(offset), bytes_(bytes) {}

    /// Gives 512.
    [[nodiscard]] u32 block_size() const noexcept override { return 512; }
    /// Gives the blocks of the range, the last one included when it is not whole.
    [[nodiscard]] u64 block_count() const noexcept override { return (bytes_ + 511) / 512; }

    /// Reads the blocks from the parent; the bytes past the end of the range are zeros.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        const u64 start = first * 512;
        const u64 size = static_cast<u64>(count) * 512;
        if (first > block_count() || count > block_count() - first || out.size() < size) {
            return fail(ErrorCode::invalid_argument, "The range is past the end of the partition");
        }
        const u64 inside = std::min(size, bytes_ - std::min(bytes_, start));
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(inside), out.begin() + static_cast<std::ptrdiff_t>(size),
                  u8{0});
        if (inside == 0) {
            return {};
        }
        return parent_.read_bytes(offset_ + start, out.subspan(0, static_cast<usize>(inside)));
    }

private:
    BlockSource& parent_;
    u64 offset_;
    u64 bytes_;
};

}  // namespace

/// Gives the name of the scheme.
const char* to_string(PartitionScheme scheme) noexcept {
    switch (scheme) {
        case PartitionScheme::none: return "None";
        case PartitionScheme::mbr: return "MBR";
        case PartitionScheme::gpt: return "GPT";
        case PartitionScheme::apple: return "Apple partition map";
    }
    return "None";
}

/// Finds the table: a GPT first (it has a protective MBR), then an Apple partition map, then an MBR.
Result<PartitionTable> read_partitions(BlockSource& source) {
    if (source_bytes(source) < 512) {
        return PartitionTable{};
    }
    auto s0 = read_at(source, 0, 512);
    if (!s0.ok()) {
        return s0.error();
    }
    const auto& sector = s0.value();
    auto gpt = read_gpt(source);
    if (!gpt.ok()) {
        return gpt.error();
    }
    if (gpt.value().has_value()) {
        auto table = std::move(*gpt.value());
        if (sector[510] == 0x55 && sector[511] == 0xAA) {
            table.disk_signature = le32(sector.data() + 440);
        }
        return table;
    }
    auto apple = read_apple(source, sector);
    if (!apple.ok()) {
        return apple.error();
    }
    if (apple.value().has_value()) {
        return std::move(*apple.value());
    }
    if (mbr_valid(sector)) {
        return read_mbr(source, sector);
    }
    return PartitionTable{};
}

/// Gives the text of the internal table.
std::string mbr_type_text(u8 type) {
    return mbr_type_name(type);
}

/// Gives the text of the internal table.
std::string gpt_type_text(const std::array<u8, 16>& type_guid) {
    return gpt_type_name(type_guid);
}

/// Tells if the type is 05h, 0Fh or 85h.
bool is_extended_mbr_type(u8 type) noexcept {
    return is_extended(type);
}

/// Reads the 32 hexadecimal digits with the four hyphens, and puts the first three fields little-endian.
std::optional<std::array<u8, 16>> parse_guid(std::string_view text) {
    if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') {
        return std::nullopt;
    }
    std::array<u8, 16> text_order{};
    usize n = 0;
    for (usize i = 0; i < text.size(); i += 2) {
        if (text[i] == '-') {
            --i;
            continue;
        }
        const auto digit = [](char c) -> int {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        };
        const int high = digit(text[i]);
        const int low = i + 1 < text.size() ? digit(text[i + 1]) : -1;
        if (high < 0 || low < 0 || n >= 16) {
            return std::nullopt;
        }
        text_order[n++] = static_cast<u8>(high * 16 + low);
    }
    if (n != 16) {
        return std::nullopt;
    }
    std::array<u8, 16> guid = text_order;
    std::reverse(guid.begin(), guid.begin() + 4);
    std::reverse(guid.begin() + 4, guid.begin() + 6);
    std::reverse(guid.begin() + 6, guid.begin() + 8);
    return guid;
}

/// Gives a byte range source over the partition.
std::unique_ptr<BlockSource> partition_source(BlockSource& parent, const Partition& partition) {
    return std::make_unique<ByteRangeSource>(parent, partition.offset, partition.bytes);
}

/// Formats the GUID: the first three fields little-endian, the other eight bytes in order.
std::string guid_text(const std::array<u8, 16>& g) {
    std::array<char, 40> text{};
    std::snprintf(text.data(), text.size(), "%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", le32(g.data()),
                  le16(g.data() + 4), le16(g.data() + 6), g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    return text.data();
}

/// Computes the reflected CRC-32 with the polynomial EDB88320h, bit by bit with a table of 256 entries.
u32 gpt_crc32(std::span<const u8> bytes) noexcept {
    static const auto kTable = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
            }
            t[i] = c;
        }
        return t;
    }();
    u32 crc = 0xFFFFFFFFU;
    for (const u8 b : bytes) {
        crc = kTable[(crc ^ b) & 0xFFU] ^ (crc >> 8U);
    }
    return crc ^ 0xFFFFFFFFU;
}

}  // namespace dc::fs
