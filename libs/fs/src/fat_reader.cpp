// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/fat_reader.hpp"

#include "deckcast/fs/msa.hpp"

#include "erase_plan_util.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The bytes of one folder record.
constexpr usize kRecordBytes = 32;
/// The attribute bits of a folder record.
constexpr u8 kAttrReadOnly = 0x01;
constexpr u8 kAttrHidden = 0x02;
constexpr u8 kAttrSystem = 0x04;
constexpr u8 kAttrVolumeId = 0x08;
constexpr u8 kAttrDirectory = 0x10;
constexpr u8 kAttrLongName = kAttrReadOnly | kAttrHidden | kAttrSystem | kAttrVolumeId;
/// The free clusters after the last cluster of a deleted folder that deleted() reads to find its next cluster.
constexpr u64 kFolderProbe = 4096;
/// The largest number of FAT sectors that the cache keeps before it starts again.
constexpr usize kFatCacheSectors = 4096;

/// The Unicode code points of the bytes 80h to FFh of code page 437, the OEM code page of short names.
constexpr std::array<u16, 128> kCp437High{
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE,
    0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6,
    0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA,
    0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502,
    0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, 0x2514,
    0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550,
    0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C,
    0x2588, 0x2584, 0x258C, 0x2590, 0x2580, 0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320,
    0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

/// Reads a little-endian u16.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Reads a little-endian u32.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U) | (static_cast<u32>(p[2]) << 16U) |
           (static_cast<u32>(p[3]) << 24U);
}

/// Appends a code point to UTF-8 text.
void put_utf8(std::string& out, u32 c) {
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

/// Appends a byte of code page 437 to UTF-8 text.
void put_cp437(std::string& out, u8 b) {
    put_utf8(out, b < 0x80 ? b : kCp437High[b - 0x80]);
}

/// Gives the text of the bytes of a short name part, without the spaces at the end. lower makes ASCII letters small
/// (the Windows NT flags of byte 12).
std::string short_part(const u8* p, usize size, bool lower) {
    usize n = size;
    while (n > 0 && p[n - 1] == ' ') {
        --n;
    }
    std::string out;
    for (usize i = 0; i < n; ++i) {
        u8 b = p[i];
        if (i == 0 && b == 0x05) {
            b = 0xE5;  // 05h in the first byte stands for E5h, which marks a deleted record.
        }
        if (lower && b >= 'A' && b <= 'Z') {
            b = static_cast<u8>(b - 'A' + 'a');
        }
        put_cp437(out, b);
    }
    return out;
}

/// Gives the name of a short folder record: the base, a dot and the extension when it has one.
std::string short_name(const u8* r) {
    std::string name = short_part(r, 8, (r[12] & 0x08U) != 0);
    const std::string ext = short_part(r + 8, 3, (r[12] & 0x10U) != 0);
    if (!ext.empty()) {
        name += "." + ext;
    }
    return name;
}

/// Gives the checksum of the 11 bytes of a short name, which each long name record of it keeps.
u8 name_checksum(const u8* r) noexcept {
    u8 sum = 0;
    for (int i = 0; i < 11; ++i) {
        sum = static_cast<u8>(((sum & 1U) != 0 ? 0x80U : 0U) + (sum >> 1U) + r[i]);
    }
    return sum;
}

/// Gives the 13 UCS-2 characters of a long name record.
std::array<u16, 13> long_chars(const u8* r) noexcept {
    std::array<u16, 13> c{};
    static constexpr std::array<u8, 13> kAt{1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (usize i = 0; i < c.size(); ++i) {
        c[i] = le16(r + kAt[i]);
    }
    return c;
}

/// Gives the UTF-8 text of UTF-16 code units up to the first zero or FFFFh.
std::string utf16_text(const std::vector<u16>& units) {
    std::string out;
    for (usize i = 0; i < units.size(); ++i) {
        u32 c = units[i];
        if (c == 0 || c == 0xFFFF) {
            break;
        }
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10U) + (units[i + 1] - 0xDC00U);
            ++i;
        } else if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;
        }
        put_utf8(out, c);
    }
    return out;
}

/// Gives the date and time of a FAT date and time pair: the year from 1980, the month, the day, and the time in
/// 2-second steps.
DateTime fat_date(u16 date, u16 time) noexcept {
    DateTime d;
    if (date == 0) {
        return d;
    }
    d.year = 1980 + (date >> 9U);
    d.month = static_cast<int>(std::clamp((date >> 5U) & 0x0FU, 1U, 12U));
    d.day = static_cast<int>(std::clamp(date & 0x1FU, 1U, 31U));
    d.hour = static_cast<int>(std::min((time >> 11U) & 0x1FU, 23U));
    d.minute = static_cast<int>(std::min((time >> 5U) & 0x3FU, 59U));
    d.second = static_cast<int>(std::min((time & 0x1FU) * 2U, 59U));
    return d;
}

/// Tells if a cluster looks like more records of a folder: at least one record, each record up to the end mark
/// with valid attribute bits, and short names without control characters.
bool looks_like_records(const std::vector<u8>& b) {
    if (b.empty() || b[0] == 0x00) {
        return false;
    }
    for (usize at = 0; at + kRecordBytes <= b.size(); at += kRecordBytes) {
        const u8* r = b.data() + at;
        if (r[0] == 0x00) {
            return true;
        }
        if ((r[11] & 0xC0U) != 0) {
            return false;
        }
        if ((r[11] & 0x3FU) == kAttrLongName) {
            continue;
        }
        for (usize i = r[0] == 0xE5 || r[0] == 0x05 ? 1 : 0; i < 11; ++i) {
            if (r[i] < 0x20) {
                return false;
            }
        }
    }
    return true;
}

/// Tells if folder records have the end mark: a record whose first byte is 0.
bool has_end_mark(const std::vector<u8>& b) {
    for (usize at = 0; at + kRecordBytes <= b.size(); at += kRecordBytes) {
        if (b[at] == 0x00) {
            return true;
        }
    }
    return false;
}

/// The name of a deleted record.
struct DeletedName {
    std::string text;     ///< The long name, else the short name.
    bool guessed{false};  ///< The first letter of the short name is not known and "_" stands for it.
};

/// Gives the name of the short record at a byte offset of the folder records. The long name records just before it,
/// with the same checksum, give the long name; the nearest one holds the first 13 characters. A delete writes E5h
/// over the first byte of each record, so the ordinals are lost and the first letter of the short name too. The
/// checksum of the long name records gives that letter back: the letter that makes the checksum agree, the
/// uppercase first letter of the long name when that one agrees. Without long name records, "_" stands for it.
DeletedName deleted_name(const std::vector<u8>& b, usize at) {
    std::array<u8, 11> s{};
    std::memcpy(s.data(), b.data() + at, s.size());
    std::vector<const u8*> parts;
    for (usize j = at; j >= kRecordBytes && parts.size() < 20;) {
        j -= kRecordBytes;
        const u8* p = b.data() + j;
        if ((p[11] & 0x3FU) != kAttrLongName || (!parts.empty() && p[13] != parts[0][13])) {
            break;
        }
        parts.push_back(p);
        if (p[0] != 0xE5 && (p[0] & 0x40U) != 0) {
            break;  // An intact last record ends the name.
        }
    }
    std::vector<u16> units;
    for (const u8* p : parts) {
        const auto chars = long_chars(p);
        units.insert(units.end(), chars.begin(), chars.end());
    }
    const std::string long_text = utf16_text(units);
    DeletedName out;
    bool long_ok = false;
    if (s[0] != 0xE5) {
        long_ok = !parts.empty() && name_checksum(s.data()) == parts[0][13];
    } else if (!parts.empty()) {
        // Try the uppercase first letter of the long name first, then each byte that a short name can hold.
        int want = long_text.empty() ? -1 : static_cast<u8>(long_text[0]);
        if (want >= 'a' && want <= 'z') {
            want = want - 'a' + 'A';
        }
        int found = -1;
        for (int c = 0x20; c <= 0xFF && found != want; ++c) {
            s[0] = static_cast<u8>(c == 0xE5 ? 0x05 : c);
            if (c != 0x20 && name_checksum(s.data()) == parts[0][13] && (found < 0 || c == want)) {
                found = c;
            }
        }
        long_ok = found >= 0;
        s[0] = long_ok ? static_cast<u8>(found) : static_cast<u8>('_');
    } else {
        s[0] = '_';
    }
    if (long_ok && !long_text.empty()) {
        out.text = long_text;
        return out;
    }
    if (s[0] == 0xE5) {
        s[0] = '_';
    }
    out.guessed = b[at] == 0xE5 && !long_ok;
    std::array<u8, 32> record{};
    std::memcpy(record.data(), b.data() + at, record.size());
    std::memcpy(record.data(), s.data(), s.size());
    out.text = short_name(record.data());
    return out;
}

/// Makes ASCII letters small, for a comparison that ignores their case.
std::string fold(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// The fields of a boot sector that open_fat() uses.
struct Bpb {
    u32 sector_bytes{0};
    u32 cluster_sectors{0};
    u32 reserved{0};
    u32 fats{0};
    u32 root_entries{0};
    u64 sectors{0};
    u32 fat_sectors{0};
    u32 root_cluster{0};
    u64 data_sectors{0};
    u32 clusters{0};
    FatType type{FatType::fat12};
};

/// Reads and checks the BIOS parameter block, and finds the FAT type from the count of clusters (section 3.5 of the
/// specification). It gives unsupported for exFAT and parse for a sector that is not a FAT boot sector.
Result<Bpb> parse_bpb(const std::array<u8, 512>& s) {
    if (std::memcmp(s.data() + 3, "EXFAT   ", 8) == 0) {
        return fail(ErrorCode::unsupported, "The volume is exFAT, which Dub does not read yet");
    }
    // An Atari ST floppy starts with a 68000 branch or with zeros, and has the same BIOS parameter block.
    if (!(s[0] == 0xEB && s[2] == 0x90) && s[0] != 0xE9 && s[0] != 0xEB && !is_atari_boot_sector(s)) {
        return fail(ErrorCode::parse, "No FAT boot sector: the first byte is not a jump");
    }
    Bpb b;
    b.sector_bytes = le16(s.data() + 11);
    b.cluster_sectors = s[13];
    b.reserved = le16(s.data() + 14);
    b.fats = s[16];
    b.root_entries = le16(s.data() + 17);
    b.sectors = le16(s.data() + 19) != 0 ? le16(s.data() + 19) : le32(s.data() + 32);
    b.fat_sectors = le16(s.data() + 22) != 0 ? le16(s.data() + 22) : le32(s.data() + 36);
    const bool sector_ok =
        b.sector_bytes == 512 || b.sector_bytes == 1024 || b.sector_bytes == 2048 || b.sector_bytes == 4096;
    const bool cluster_ok = b.cluster_sectors != 0 && (b.cluster_sectors & (b.cluster_sectors - 1)) == 0;
    if (!sector_ok || !cluster_ok || b.reserved == 0 || b.fats == 0 || b.fats > 4 || b.fat_sectors == 0 ||
        b.sectors == 0) {
        return fail(ErrorCode::parse, "No FAT boot sector: the BIOS parameter block is not valid");
    }
    if (std::memcmp(s.data() + 3, "NTFS    ", 8) == 0) {
        return fail(ErrorCode::parse, "The volume is NTFS, not FAT");
    }
    const u64 root_sectors = (static_cast<u64>(b.root_entries) * kRecordBytes + b.sector_bytes - 1) / b.sector_bytes;
    const u64 meta = b.reserved + static_cast<u64>(b.fats) * b.fat_sectors + root_sectors;
    if (meta >= b.sectors) {
        return fail(ErrorCode::parse, "The FAT volume has no data region");
    }
    b.data_sectors = b.sectors - meta;
    const u64 clusters = b.data_sectors / b.cluster_sectors;
    if (clusters == 0 || clusters > 0x0FFFFFF5U) {
        return fail(ErrorCode::parse, "The FAT volume has a count of clusters that is not valid");
    }
    b.clusters = static_cast<u32>(clusters);
    b.type = clusters < 4085 ? FatType::fat12 : clusters < 65525 ? FatType::fat16 : FatType::fat32;
    if (b.type == FatType::fat32) {
        b.root_cluster = le32(s.data() + 44);
        if (b.root_cluster < 2 || b.root_cluster >= b.clusters + 2) {
            return fail(ErrorCode::parse, "The FAT32 root cluster is not valid");
        }
    } else if (b.root_entries == 0) {
        return fail(ErrorCode::parse, "The FAT12 or FAT16 volume has no root folder");
    }
    // The FAT must hold an entry for each cluster.
    const u64 needed = b.type == FatType::fat12   ? (static_cast<u64>(b.clusters) + 2) * 3 / 2
                       : b.type == FatType::fat16 ? (static_cast<u64>(b.clusters) + 2) * 2
                                                  : (static_cast<u64>(b.clusters) + 2) * 4;
    if (static_cast<u64>(b.fat_sectors) * b.sector_bytes < needed) {
        return fail(ErrorCode::parse, "The FAT is smaller than the count of clusters");
    }
    return b;
}

}  // namespace

/// Gives the name of the type.
const char* to_string(FatType type) noexcept {
    switch (type) {
        case FatType::fat12: return "FAT12";
        case FatType::fat16: return "FAT16";
        case FatType::fat32: return "FAT32";
    }
    return "FAT";
}

/// Keeps the source and the limits.
FatVolume::FatVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

/// Gives the offset of cluster 2 plus the clusters before this one.
u64 FatVolume::cluster_offset(u32 cluster) const noexcept {
    return data_offset_ + static_cast<u64>(cluster - 2) * info_.cluster_bytes;
}

/// Tells if a FAT value is not a next cluster in the volume.
bool FatVolume::chain_ends(u32 value) const noexcept {
    return value < 2 || value >= info_.clusters + 2;
}

/// Reads the FAT entry of the cluster from the first FAT, through the sector cache. A FAT12 entry can cross two
/// sectors.
Result<u32> FatVolume::next_cluster(u32 cluster) {
    const u64 at = info_.type == FatType::fat12   ? static_cast<u64>(cluster) * 3 / 2
                   : info_.type == FatType::fat16 ? static_cast<u64>(cluster) * 2
                                                  : static_cast<u64>(cluster) * 4;
    const usize size = info_.type == FatType::fat32 ? 4 : 2;
    std::array<u8, 4> bytes{};
    for (usize i = 0; i < size; ++i) {
        const u64 offset = at + i;
        const u64 sector = offset / info_.sector_bytes;
        auto it = fat_cache_.find(sector);
        if (it == fat_cache_.end()) {
            if (fat_cache_.size() >= kFatCacheSectors) {
                fat_cache_.clear();
            }
            std::vector<u8> data(info_.sector_bytes);
            if (auto r = source_->read_bytes(fat_offset_ + sector * info_.sector_bytes, data); !r.ok()) {
                return r.error();
            }
            it = fat_cache_.emplace(sector, std::move(data)).first;
        }
        bytes[i] = it->second[static_cast<usize>(offset % info_.sector_bytes)];
    }
    switch (info_.type) {
        case FatType::fat12: {
            const u16 v = le16(bytes.data());
            const u32 e = (cluster & 1U) != 0 ? v >> 4U : v & 0x0FFFU;
            return e >= 0xFF7 ? 0x0FFFFFFFU : e;
        }
        case FatType::fat16: {
            const u32 e = le16(bytes.data());
            return e >= 0xFFF7 ? 0x0FFFFFFFU : e;
        }
        case FatType::fat32: return le32(bytes.data()) & 0x0FFFFFFFU;
    }
    return 0x0FFFFFFFU;
}

/// Follows the chain of the entry and joins clusters that follow each other into one range.
Result<std::vector<Extent>> FatVolume::extents(const Entry& entry) {
    std::vector<Extent> out;
    if (entry.id < 2 || entry.id >= info_.clusters + 2ULL) {
        return out;
    }
    const u64 limit = entry.folder ? limits_.max_folder_bytes : entry.size;
    u64 have = 0;
    u32 cluster = static_cast<u32>(entry.id);
    for (u32 n = 0; n <= info_.clusters && have < limit; ++n) {
        const u64 offset = cluster_offset(cluster);
        if (!out.empty() && out.back().block + out.back().length == offset) {
            out.back().length += info_.cluster_bytes;
        } else {
            out.push_back({offset, info_.cluster_bytes});
        }
        have += info_.cluster_bytes;
        auto next = next_cluster(cluster);
        if (!next.ok()) {
            return next.error();
        }
        if (chain_ends(next.value())) {
            break;
        }
        cluster = next.value();
    }
    if (!entry.folder) {
        if (have < entry.size) {
            return fail(ErrorCode::parse, "The cluster chain of " + entry.name + " is shorter than the file");
        }
        // The last range ends at the end of the file.
        u64 extra = have - entry.size;
        while (extra > 0 && !out.empty()) {
            const u64 cut = std::min(extra, out.back().length);
            out.back().length -= cut;
            extra -= cut;
            if (out.back().length == 0) {
                out.pop_back();
            }
        }
    }
    return out;
}

/// Reads the fixed root region, or the clusters of the folder up to the limit.
Result<std::vector<u8>> FatVolume::folder_bytes(const Entry& folder) {
    if (folder.id == 0) {
        if (info_.type == FatType::fat32) {
            return std::vector<u8>{};
        }
        std::vector<u8> out(static_cast<usize>(root_entries_) * kRecordBytes);
        if (auto r = source_->read_bytes(root_offset_, out); !r.ok()) {
            return r.error();
        }
        return out;
    }
    auto ranges = extents(folder);
    if (!ranges.ok()) {
        return ranges.error();
    }
    std::vector<u8> out;
    for (const auto& e : ranges.value()) {
        if (out.size() + e.length > limits_.max_folder_bytes) {
            break;
        }
        const usize at = out.size();
        out.resize(at + static_cast<usize>(e.length));
        if (auto r = source_->read_bytes(e.block, std::span<u8>(out).subspan(at)); !r.ok()) {
            return r.error();
        }
    }
    return out;
}

/// Reads the records: long name records before a short record give its long name when their checksum agrees.
Result<std::vector<FatVolume::Record>> FatVolume::records(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, folder.name + " is not a folder");
    }
    auto bytes = folder_bytes(folder);
    if (!bytes.ok()) {
        return bytes.error();
    }
    const auto& b = bytes.value();
    std::vector<Record> out;
    usize start = 0;  // The first long name record of the name that is read.
    std::vector<u16> long_name;
    int expect = 0;         // The ordinal of the next long name record, or 0.
    bool complete = false;  // All long name records were read; the short record comes next.
    u8 checksum = 0;
    for (usize at = 0; at + kRecordBytes <= b.size(); at += kRecordBytes) {
        const u8* r = b.data() + at;
        if (r[0] == 0x00) {
            break;
        }
        if (r[0] == 0xE5) {
            expect = 0;
            complete = false;
            continue;
        }
        const u8 attr = r[11];
        if ((attr & 0x3FU) == kAttrLongName) {
            const int ordinal = r[0] & 0x3F;
            if ((r[0] & 0x40U) != 0) {
                // The last record of a long name comes first; a name has at most 20 records (255 characters).
                expect = ordinal >= 1 && ordinal <= 20 ? ordinal : 0;
                checksum = r[13];
                start = at;
                long_name.assign(static_cast<usize>(expect) * 13, 0xFFFF);
            }
            complete = false;
            if (expect == 0 || ordinal != expect || r[13] != checksum) {
                expect = 0;
                continue;
            }
            const auto chars = long_chars(r);
            std::copy(chars.begin(), chars.end(), long_name.begin() + (ordinal - 1) * 13);
            --expect;
            complete = expect == 0;
            continue;
        }
        const bool has_long = complete && name_checksum(r) == checksum;
        expect = 0;
        complete = false;
        if ((attr & kAttrVolumeId) != 0) {
            continue;
        }
        Entry e;
        e.name = has_long ? utf16_text(long_name) : short_name(r);
        if (e.name.empty() || e.name == "." || e.name == "..") {
            continue;
        }
        e.folder = (attr & kAttrDirectory) != 0;
        e.hidden = (attr & kAttrHidden) != 0;
        e.size = e.folder ? 0 : le32(r + 28);
        e.modified = fat_date(le16(r + 24), le16(r + 22));
        u32 first = le16(r + 26);
        if (info_.type == FatType::fat32) {
            first |= static_cast<u32>(le16(r + 20)) << 16U;
        }
        e.id = first;
        e.mode = attr;
        out.push_back({std::move(e), has_long ? start : at, at});
        if (out.size() >= limits_.max_entries) {
            break;
        }
    }
    return out;
}

/// Gives the entries of the records, folders first.
Result<std::vector<Entry>> FatVolume::list(const Entry& folder) {
    auto found = records(folder);
    if (!found.ok()) {
        return found.error();
    }
    std::vector<Entry> out;
    out.reserve(found.value().size());
    for (auto& r : found.value()) {
        out.push_back(std::move(r.entry));
    }
    std::stable_sort(out.begin(), out.end(), [](const Entry& x, const Entry& y) { return x.folder && !y.folder; });
    return out;
}

/// Follows the chain from the first cluster. A loop or a chain longer than the volume stops at the count of
/// clusters.
Result<std::vector<u32>> FatVolume::chain(u32 first) {
    std::vector<u32> out;
    if (first < 2 || first >= info_.clusters + 2ULL) {
        return out;
    }
    u32 cluster = first;
    for (u32 n = 0; n < info_.clusters; ++n) {
        out.push_back(cluster);
        auto next = next_cluster(cluster);
        if (!next.ok()) {
            return next.error();
        }
        if (chain_ends(next.value())) {
            break;
        }
        cluster = next.value();
    }
    return out;
}

/// Gives the fixed root region, or the clusters of the folder.
Result<std::vector<Extent>> FatVolume::record_places(const Entry& folder) {
    if (folder.id == 0) {
        if (info_.type == FatType::fat32) {
            return std::vector<Extent>{};
        }
        return std::vector<Extent>{{root_offset_, static_cast<u64>(root_entries_) * kRecordBytes}};
    }
    return extents(folder);
}

/// Collects the clusters of the entries and of all entries below them, marks their records deleted (0xE5, the rest
/// zeros, so that the names are gone too), sets the FAT entries of the clusters to 0 in each FAT, and marks the free
/// count of the FAT32 FSInfo sector as not known.
Result<ErasePlan> FatVolume::plan_erase(const std::vector<std::string>& paths) {
    ErasePlan plan;
    std::vector<u32> clusters;
    for (const auto& path : paths) {
        if (auto added = add_to_plan(path, plan, clusters); !added.ok()) {
            return added.error();
        }
    }
    plan.data = detail::cluster_extents(clusters, info_.cluster_bytes, [this](u32 c) { return cluster_offset(c); });
    auto fat = free_patches(std::move(clusters));
    if (!fat.ok()) {
        return fat.error();
    }
    for (auto& p : fat.value()) {
        plan.remove.push_back(std::move(p));
    }
    return plan;
}

/// Finds the records of the path in its folder, adds their patches, and adds the clusters of the entry and of the
/// entries below it.
Result<void> FatVolume::add_to_plan(const std::string& path, ErasePlan& plan, std::vector<u32>& clusters) {
    const auto [folder_path, name] = detail::split_path(path);
    auto folder = find(folder_path);
    if (!folder.ok()) {
        return folder.error();
    }
    auto listed = records(folder.value());
    if (!listed.ok()) {
        return listed.error();
    }
    const auto it = std::find_if(listed.value().begin(), listed.value().end(),
                                 [&](const Record& r) { return names_match(r.entry.name, name); });
    if (it == listed.value().end()) {
        return fail(ErrorCode::not_found, "No such entry: " + path);
    }
    auto places = record_places(folder.value());
    if (!places.ok()) {
        return places.error();
    }
    for (usize at = it->first; at <= it->last; at += kRecordBytes) {
        const auto place = detail::place_in(places.value(), at);
        if (!place) {
            return fail(ErrorCode::parse, "A record of " + it->entry.name + " is outside its folder");
        }
        std::vector<u8> record(kRecordBytes, 0);
        record[0] = 0xE5;
        plan.remove.push_back({*place, std::move(record)});
    }
    return detail::visit_tree(*this, it->entry, path, limits_.max_depth,
                              [&](const std::string& /*at*/, const Entry& e) -> Result<void> {
                                  detail::count_entry(plan, e);
                                  auto c = chain(static_cast<u32>(std::min<u64>(e.id, 0xFFFFFFFFU)));
                                  if (!c.ok()) {
                                      return c.error();
                                  }
                                  clusters.insert(clusters.end(), c.value().begin(), c.value().end());
                                  return {};
                              });
}

/// Reads each FAT sector that holds an entry of a cluster, sets the entries to 0 (a FAT12 entry keeps the half byte
/// of its neighbour, a FAT32 entry keeps its 4 high bits), and writes the sectors at each FAT. FAT32 also gets the
/// free count and the next free cluster of FSInfo set to 0xFFFFFFFF (not known).
Result<std::vector<BytePatch>> FatVolume::free_patches(std::vector<u32> clusters) {
    std::sort(clusters.begin(), clusters.end());
    clusters.erase(std::unique(clusters.begin(), clusters.end()), clusters.end());
    std::vector<std::pair<u64, std::vector<u8>>> sectors;
    // Gives the byte at an offset of the first FAT, read once for each sector. The clusters come in order, so a
    // sector is the last one or a new one.
    const auto byte_at = [&](u64 offset) -> Result<u8*> {
        const u64 sector = offset / info_.sector_bytes;
        auto found = std::find_if(sectors.rbegin(), sectors.rend(), [&](const auto& s) { return s.first == sector; });
        if (found == sectors.rend()) {
            std::vector<u8> data(info_.sector_bytes);
            if (auto r = source_->read_bytes(fat_offset_ + sector * info_.sector_bytes, data); !r.ok()) {
                return r.error();
            }
            sectors.emplace_back(sector, std::move(data));
            return sectors.back().second.data() + offset % info_.sector_bytes;
        }
        return found->second.data() + offset % info_.sector_bytes;
    };
    for (const u32 c : clusters) {
        const u64 at = info_.type == FatType::fat12   ? static_cast<u64>(c) * 3 / 2
                       : info_.type == FatType::fat16 ? static_cast<u64>(c) * 2
                                                      : static_cast<u64>(c) * 4;
        auto lo = byte_at(at);
        if (!lo.ok()) {
            return lo.error();
        }
        auto hi = byte_at(at + 1);
        if (!hi.ok()) {
            return hi.error();
        }
        switch (info_.type) {
            case FatType::fat12:
                if ((c & 1U) != 0) {
                    *lo.value() &= 0x0FU;
                    *hi.value() = 0;
                } else {
                    *lo.value() = 0;
                    *hi.value() &= 0xF0U;
                }
                break;
            case FatType::fat16:
                *lo.value() = 0;
                *hi.value() = 0;
                break;
            case FatType::fat32: {
                auto b2 = byte_at(at + 2);
                if (!b2.ok()) {
                    return b2.error();
                }
                auto b3 = byte_at(at + 3);
                if (!b3.ok()) {
                    return b3.error();
                }
                *lo.value() = 0;
                *hi.value() = 0;
                *b2.value() = 0;
                *b3.value() &= 0xF0U;
                break;
            }
        }
    }
    std::sort(sectors.begin(), sectors.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<u64> tables;
    for (u32 k = 0; k < info_.fats; ++k) {
        tables.push_back(fat_offset_ + static_cast<u64>(k) * fat_bytes_);
    }
    auto out = detail::sector_patches(sectors, tables, info_.sector_bytes);
    if (info_.type == FatType::fat32 && fsinfo_offset_ != 0 && !clusters.empty()) {
        out.push_back({fsinfo_offset_ + 488, std::vector<u8>(8, 0xFF)});
    }
    return out;
}

/// Finds the cluster of the offset from the start of the chain, or from the cluster of the last read of the same
/// file when the offset is after it, then copies cluster by cluster.
Result<usize> FatVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, file.name + " is a folder");
    }
    if (offset >= file.size || out.empty()) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    if (file.id < 2 || file.id >= info_.clusters + 2ULL) {
        return fail(ErrorCode::parse, "The file " + file.name + " has no valid first cluster");
    }
    const u64 index = offset / info_.cluster_bytes;
    u32 cluster = static_cast<u32>(file.id);
    u64 at = 0;
    if (last_first_ == file.id && last_index_ <= index) {
        cluster = last_cluster_;
        at = last_index_;
    }
    for (; at < index; ++at) {
        auto next = next_cluster(cluster);
        if (!next.ok()) {
            return next.error();
        }
        if (chain_ends(next.value())) {
            return fail(ErrorCode::parse, "The cluster chain of " + file.name + " is shorter than the file");
        }
        cluster = next.value();
    }
    u64 done = 0;
    u64 inside = offset % info_.cluster_bytes;
    while (done < want) {
        const u64 n = std::min<u64>(want - done, info_.cluster_bytes - inside);
        if (auto r = source_->read_bytes(cluster_offset(cluster) + inside,
                                         out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
            !r.ok()) {
            return r.error();
        }
        done += n;
        inside = 0;
        last_first_ = static_cast<u32>(file.id);
        last_index_ = at;
        last_cluster_ = cluster;
        if (done < want) {
            auto next = next_cluster(cluster);
            if (!next.ok()) {
                return next.error();
            }
            if (chain_ends(next.value())) {
                return fail(ErrorCode::parse, "The cluster chain of " + file.name + " is shorter than the file");
            }
            cluster = next.value();
            ++at;
        }
    }
    return static_cast<usize>(done);
}

/// Reads the FAT entry of the cluster.
Result<bool> FatVolume::cluster_free(u32 cluster) {
    auto next = next_cluster(cluster);
    if (!next.ok()) {
        return next.error();
    }
    return next.value() == 0;
}

/// Takes the first cluster and the free clusters after it, then checks the data and its header.
Result<std::optional<RecoveredFile>> FatVolume::recover_file(RecoveredFile item, u32 first) {
    const u64 size = item.entry.size;
    if (size == 0 || first < 2 || first >= info_.clusters + 2ULL) {
        return std::optional<RecoveredFile>{};
    }
    const u64 need = (size + info_.cluster_bytes - 1) / info_.cluster_bytes;
    // A guess that skips more used clusters than this is not useful.
    const u64 probe_limit = need + 65536;
    u64 got = 0;
    bool skipped = false;
    std::vector<Extent> ranges;
    for (u64 c = first, probed = 0; got < need && c < info_.clusters + 2ULL && probed < probe_limit; ++c, ++probed) {
        auto free = cluster_free(static_cast<u32>(c));
        if (!free.ok()) {
            return free.error();
        }
        if (!free.value()) {
            if (c == first) {
                return std::optional<RecoveredFile>{};  // A live file uses the first cluster now.
            }
            skipped = true;
            continue;
        }
        const u64 offset = cluster_offset(static_cast<u32>(c));
        if (!ranges.empty() && ranges.back().block + ranges.back().length == offset) {
            ranges.back().length += info_.cluster_bytes;
        } else {
            ranges.push_back({offset, info_.cluster_bytes});
        }
        ++got;
    }
    if (got < need) {
        return std::optional<RecoveredFile>{};
    }
    u64 extra = need * info_.cluster_bytes - size;
    ranges.back().length -= extra;
    auto meaningful = has_meaningful_data(*source_, ranges);
    if (!meaningful.ok()) {
        return meaningful.error();
    }
    if (!meaningful.value()) {
        return std::optional<RecoveredFile>{};
    }
    std::array<u8, 16> head{};
    const usize head_size = static_cast<usize>(std::min<u64>(head.size(), ranges.front().length));
    if (auto r = source_->read_bytes(ranges.front().block, std::span<u8>(head.data(), head_size)); !r.ok()) {
        return r.error();
    }
    item.entry.extents = std::move(ranges);
    item.entry.id = first;
    item.confidence = skipped ? Confidence::medium : Confidence::high;
    if (header_matches(item.entry.name, std::span<const u8>(head.data(), head_size)) == false) {
        item.confidence = Confidence::low;
    }
    return std::optional<RecoveredFile>(std::move(item));
}

/// Reads each record: deleted records give items, live folders and deleted folders go to the queue.
Result<void> FatVolume::scan_folder(const ScanFolder& folder, std::vector<ScanFolder>& todo, std::set<u32>& seen,
                                    std::vector<RecoveredFile>& out) {
    const auto& b = folder.bytes;
    for (usize at = 0; at + kRecordBytes <= b.size() && out.size() < limits_.max_entries; at += kRecordBytes) {
        const u8* r = b.data() + at;
        if (r[0] == 0x00) {
            break;
        }
        const u8 attr = r[11];
        if ((attr & 0x3FU) == kAttrLongName || (attr & kAttrVolumeId) != 0 || r[0] == '.') {
            continue;
        }
        u32 first = le16(r + 26);
        if (info_.type == FatType::fat32) {
            first |= static_cast<u32>(le16(r + 20)) << 16U;
        }
        const bool is_folder = (attr & kAttrDirectory) != 0;
        const bool deleted = r[0] == 0xE5 || folder.gone;
        if (!deleted) {
            continue;  // deleted() reads the live folders.
        }
        const DeletedName name = deleted_name(b, at);
        RecoveredFile item;
        item.entry.name = name.text;
        item.entry.folder = is_folder;
        item.entry.hidden = (attr & kAttrHidden) != 0;
        item.entry.size = is_folder ? 0 : le32(r + 28);
        item.entry.modified = fat_date(le16(r + 24), le16(r + 22));
        item.entry.mode = attr;
        item.path = folder.path + "/" + name.text;
        item.kind = RecoveredKind::deleted;
        item.name_guessed = name.guessed;
        if (!is_folder) {
            auto file = recover_file(std::move(item), first);
            if (!file.ok()) {
                return file.error();
            }
            if (file.value().has_value()) {
                out.push_back(std::move(*file.value()));
            }
            continue;
        }
        // A deleted folder: its first cluster must be free and start with the "." record.
        if (first < 2 || first >= info_.clusters + 2ULL || folder.depth >= limits_.max_depth ||
            !seen.insert(first).second) {
            continue;
        }
        auto free = cluster_free(first);
        if (!free.ok()) {
            return free.error();
        }
        if (!free.value()) {
            continue;
        }
        std::vector<u8> bytes(info_.cluster_bytes);
        if (auto rd = source_->read_bytes(cluster_offset(first), bytes); !rd.ok()) {
            return rd.error();
        }
        if (std::memcmp(bytes.data(), ".          ", 11) != 0 || (bytes[11] & kAttrDirectory) == 0) {
            continue;
        }
        item.entry.id = first;
        item.entry.extents.push_back({cluster_offset(first), info_.cluster_bytes});
        item.confidence = Confidence::medium;
        // While the records have no end mark, the folder goes on in a later cluster. Its chain is lost, so take the
        // next free clusters that look like records and do not start another folder. A folder grows when a file is
        // added, so the next cluster can be after the data of its files.
        u64 probed = 0;
        for (u64 c = first + 1ULL; !has_end_mark(bytes) && c < info_.clusters + 2ULL && probed < kFolderProbe &&
                                   bytes.size() + info_.cluster_bytes <= limits_.max_folder_bytes;
             ++c, ++probed) {
            auto next_free = cluster_free(static_cast<u32>(c));
            if (!next_free.ok()) {
                return next_free.error();
            }
            if (!next_free.value()) {
                continue;
            }
            std::vector<u8> more(info_.cluster_bytes);
            if (auto rd = source_->read_bytes(cluster_offset(static_cast<u32>(c)), more); !rd.ok()) {
                return rd.error();
            }
            if (more[0] == '.' || !looks_like_records(more)) {
                continue;
            }
            bytes.insert(bytes.end(), more.begin(), more.end());
            const u64 offset = cluster_offset(static_cast<u32>(c));
            if (item.entry.extents.back().block + item.entry.extents.back().length == offset) {
                item.entry.extents.back().length += info_.cluster_bytes;
            } else {
                item.entry.extents.push_back({offset, info_.cluster_bytes});
            }
            probed = 0;
        }
        todo.push_back({std::move(bytes), item.path, true, folder.depth + 1, {}});
        out.push_back(std::move(item));
    }
    return {};
}

/// Reads the root folder, then each folder of the queue.
Result<std::vector<RecoveredFile>> FatVolume::deleted() {
    std::vector<RecoveredFile> out;
    std::set<u32> seen;
    if (root_.id != 0) {
        seen.insert(static_cast<u32>(root_.id));
    }
    auto root = folder_bytes(root_);
    if (!root.ok()) {
        return root.error();
    }
    std::vector<ScanFolder> todo;
    todo.push_back({std::move(root.value()), "", false, 0, root_});
    while (!todo.empty() && out.size() < limits_.max_entries) {
        const ScanFolder folder = std::move(todo.back());
        todo.pop_back();
        if (auto r = scan_folder(folder, todo, seen, out); !r.ok()) {
            return r.error();
        }
        if (folder.gone || folder.depth >= limits_.max_depth) {
            continue;
        }
        auto items = list(folder.entry);
        if (!items.ok()) {
            return items.error();
        }
        for (const auto& e : items.value()) {
            if (!e.folder || e.id < 2 || e.id >= info_.clusters + 2ULL || !seen.insert(static_cast<u32>(e.id)).second) {
                continue;
            }
            auto bytes = folder_bytes(e);
            if (!bytes.ok()) {
                return bytes.error();
            }
            todo.push_back({std::move(bytes.value()), folder.path + "/" + e.name, false, folder.depth + 1, e});
        }
    }
    std::sort(out.begin(), out.end(), [](const RecoveredFile& x, const RecoveredFile& y) { return x.path < y.path; });
    return out;
}

/// Reads the FAT entry of each cluster of the data region.
Result<std::vector<Extent>> FatVolume::free_space() {
    std::vector<Extent> out;
    for (u64 c = 2; c < info_.clusters + 2ULL; ++c) {
        auto free = cluster_free(static_cast<u32>(c));
        if (!free.ok()) {
            return free.error();
        }
        if (!free.value()) {
            continue;
        }
        const u64 offset = cluster_offset(static_cast<u32>(c));
        if (!out.empty() && out.back().block + out.back().length == offset) {
            out.back().length += info_.cluster_bytes;
        } else {
            out.push_back({offset, info_.cluster_bytes});
        }
    }
    return out;
}

/// Reads the boot sector, sets the regions, and takes the label from the root folder.
Result<FatVolume> open_fat(BlockSource& source, const ReadLimits& limits) {
    std::array<u8, 512> s{};
    if (source.block_count() * source.block_size() < s.size()) {
        return fail(ErrorCode::parse, "The source is too small for a FAT volume");
    }
    if (auto r = source.read_bytes(0, s); !r.ok()) {
        return r.error();
    }
    auto bpb = parse_bpb(s);
    if (!bpb.ok()) {
        return bpb.error();
    }
    const auto& b = bpb.value();
    FatVolume v(source, limits);
    v.info_.type = b.type;
    v.info_.sector_bytes = b.sector_bytes;
    v.info_.cluster_bytes = b.sector_bytes * b.cluster_sectors;
    v.info_.clusters = b.clusters;
    v.info_.sectors = b.sectors;
    v.info_.fats = b.fats;
    v.info_.oem = std::string(reinterpret_cast<const char*>(s.data() + 3), 8);
    while (!v.info_.oem.empty() && (v.info_.oem.back() == ' ' || v.info_.oem.back() == '\0')) {
        v.info_.oem.pop_back();
    }
    const usize ext = b.type == FatType::fat32 ? 64 : 36;  // The extended boot record fields.
    if (s[ext + 2] == 0x29) {
        v.info_.serial = le32(s.data() + ext + 3);
        v.info_.label = short_part(s.data() + ext + 7, 11, false);
        if (v.info_.label == "NO NAME") {
            v.info_.label.clear();
        }
    }
    v.fat_offset_ = static_cast<u64>(b.reserved) * b.sector_bytes;
    v.fat_bytes_ = static_cast<u64>(b.fat_sectors) * b.sector_bytes;
    if (b.type == FatType::fat32) {
        // FSInfo is in the reserved sectors; its signatures must be there.
        const u32 fsinfo = le16(s.data() + 48);
        std::array<u8, 512> f{};
        if (fsinfo != 0 && fsinfo < b.reserved && b.sector_bytes >= f.size() &&
            source.read_bytes(static_cast<u64>(fsinfo) * b.sector_bytes, f).ok() && le32(f.data()) == 0x41615252U &&
            le32(f.data() + 484) == 0x61417272U) {
            v.fsinfo_offset_ = static_cast<u64>(fsinfo) * b.sector_bytes;
        }
    }
    v.root_offset_ = v.fat_offset_ + static_cast<u64>(b.fats) * b.fat_sectors * b.sector_bytes;
    v.root_entries_ = b.root_entries;
    const u64 root_sectors = (static_cast<u64>(b.root_entries) * kRecordBytes + b.sector_bytes - 1) / b.sector_bytes;
    v.data_offset_ = v.root_offset_ + root_sectors * b.sector_bytes;
    v.root_.name = "/";
    v.root_.folder = true;
    v.root_.id = b.type == FatType::fat32 ? b.root_cluster : 0;
    // The volume label record of the root folder wins over the boot sector, as Windows shows it.
    auto root = v.folder_bytes(v.root_);
    if (!root.ok()) {
        return root.error();
    }
    const auto& r = root.value();
    for (usize at = 0; at + kRecordBytes <= r.size() && r[at] != 0; at += kRecordBytes) {
        const u8 attr = r[at + 11];
        if (r[at] != 0xE5 && (attr & 0x3FU) != kAttrLongName &&
            (attr & (kAttrVolumeId | kAttrDirectory)) == kAttrVolumeId) {
            v.info_.label = short_part(r.data() + at, 11, false);
            break;
        }
    }
    return v;
}

/// Tells if the boot sector passes the checks of open_fat().
bool has_fat(BlockSource& source) {
    std::array<u8, 512> s{};
    if (source.block_count() * source.block_size() < s.size() || !source.read_bytes(0, s).ok()) {
        return false;
    }
    return parse_bpb(s).ok();
}

/// Compares the two names with the rule of the file system.
bool FatVolume::names_match(std::string_view entry_name, std::string_view path_part) const {
    return fold(entry_name) == fold(path_part);
}

/// Gives the depth limit of the read limits.
int FatVolume::max_depth() const noexcept {
    return limits_.max_depth;
}

/// Opens only a folder that walk() can read.
bool FatVolume::can_open(const Entry& entry) const noexcept {
    return entry.folder && entry.id != 0;
}

}  // namespace dc::fs
