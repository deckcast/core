// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The editor of a FAT12, FAT16 or FAT32 volume on a drive, from the public Microsoft FAT description: the BIOS
// parameter block, the 12-bit, 16-bit and 28-bit FAT entries, the fixed root folder of FAT12 and FAT16, the root
// cluster and the FSInfo sector of FAT32, the 32-byte directory entries and the long name entries.

#include "fat_editor.hpp"

#include <deckcast/fs/fat32.hpp>

#include "udf_descriptors.hpp"

#include <algorithm>
#include <cstring>
#include <set>

namespace dc::fs::detail {

namespace {

/// The size of a directory entry.
constexpr usize kEntry = 32;
/// The characters of a long name entry.
constexpr usize kLongChars = 13;
/// The places of the 13 UTF-16 characters in a long name entry.
constexpr std::array<usize, kLongChars> kLongPlace{1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
/// The attribute bits.
constexpr u8 kVolume = 0x08;
constexpr u8 kFolder = 0x10;
constexpr u8 kArchive = 0x20;
constexpr u8 kLongName = 0x0F;
/// The first byte of a deleted entry.
constexpr u8 kDeleted = 0xE5;
/// The bytes of data that one write to the drive takes at most.
constexpr u64 kWriteChunk = u64{4} << 20U;

/// Gives a 16-bit little-endian value.
u32 get16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Gives a 32-bit little-endian value.
u32 get32(const u8* p) noexcept {
    return get16(p) | (get16(p + 2) << 16U);
}

/// Puts a 16-bit little-endian value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Puts a 32-bit little-endian value.
void put32(u8* p, u32 v) noexcept {
    put16(p, v & 0xFFFFU);
    put16(p + 2, v >> 16U);
}

/// Puts an ASCII letter in upper case.
char upper(char c) noexcept {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

/// Puts a UTF-16 unit of an ASCII letter in upper case.
char16_t upper16(char16_t c) noexcept {
    return c >= u'a' && c <= u'z' ? static_cast<char16_t>(c - u'a' + u'A') : c;
}

/// Compares two UTF-16 names without regard to the case of ASCII letters.
bool same_name(const std::u16string& a, const std::u16string& b) noexcept {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char16_t x, char16_t y) { return upper16(x) == upper16(y); });
}

/// Tells if a name has a character that FAT does not allow, or is "." or "..".
bool bad_name(std::string_view name) noexcept {
    if (name.empty() || name == "." || name == ".." || name.size() > 255) {
        return true;
    }
    return std::any_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20 ||
               std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos;
    });
}

/// Gives the 8.3 text of a short name ("README.TXT") in ASCII.
std::u16string short_text(const u8* e) {
    std::u16string out;
    for (usize i = 0; i < 8 && e[i] != ' '; ++i) {
        out += static_cast<char16_t>(i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
    }
    if (e[8] != ' ') {
        out += u'.';
        for (usize i = 8; i < 11 && e[i] != ' '; ++i) {
            out += static_cast<char16_t>(e[i]);
        }
    }
    return out;
}

/// Gives the FAT date of a date: the years from 1980, the month and the day.
u32 fat_date(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980) {
        return (1U << 5U) | 1U;
    }
    if (d.year > 2107) {
        return (127U << 9U) | (12U << 5U) | 31U;
    }
    return (static_cast<u32>(d.year - 1980) << 9U) | (static_cast<u32>(std::clamp(d.month, 1, 12)) << 5U) |
           static_cast<u32>(std::clamp(d.day, 1, 31));
}

/// Gives the FAT time of a date: the hours, the minutes and the seconds divided by 2.
u32 fat_time(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980 || d.year > 2107) {
        return 0;
    }
    return (static_cast<u32>(std::clamp(d.hour, 0, 23)) << 11U) |
           (static_cast<u32>(std::clamp(d.minute, 0, 59)) << 5U) | static_cast<u32>(std::clamp(d.second, 0, 59) / 2);
}

/// Writes the dates and the first cluster into a short entry.
void put_dates_and_cluster(u8* e, const DateTime& modified, u32 cluster) {
    const u32 date = fat_date(modified);
    const u32 time = fat_time(modified);
    put16(e + 14, time);
    put16(e + 16, date);
    put16(e + 18, date);
    put16(e + 20, cluster >> 16U);
    put16(e + 22, time);
    put16(e + 24, date);
    put16(e + 26, cluster & 0xFFFFU);
}

/// Splits a path into its names.
std::vector<std::string> split_path(std::string_view path) {
    std::vector<std::string> out;
    usize at = 0;
    while (at <= path.size()) {
        const usize slash = path.find('/', at);
        const usize end = slash == std::string_view::npos ? path.size() : slash;
        if (end > at) {
            out.emplace_back(path.substr(at, end - at));
        }
        if (slash == std::string_view::npos) {
            break;
        }
        at = slash + 1;
    }
    return out;
}

/// Gives the UTF-8 text of a UTF-16 name.
std::string utf8_of(const std::u16string& name) {
    std::string out;
    for (usize i = 0; i < name.size(); ++i) {
        u32 v = name[i];
        if (v >= 0xD800 && v < 0xDC00 && i + 1 < name.size() && name[i + 1] >= 0xDC00 && name[i + 1] < 0xE000) {
            v = 0x10000 + ((v - 0xD800) << 10U) + (name[++i] - 0xDC00U);
        }
        if (v < 0x80) {
            out += static_cast<char>(v);
        } else if (v < 0x800) {
            out += static_cast<char>(0xC0 | (v >> 6U));
            out += static_cast<char>(0x80 | (v & 0x3F));
        } else if (v < 0x10000) {
            out += static_cast<char>(0xE0 | (v >> 12U));
            out += static_cast<char>(0x80 | ((v >> 6U) & 0x3F));
            out += static_cast<char>(0x80 | (v & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (v >> 18U));
            out += static_cast<char>(0x80 | ((v >> 12U) & 0x3F));
            out += static_cast<char>(0x80 | ((v >> 6U) & 0x3F));
            out += static_cast<char>(0x80 | (v & 0x3F));
        }
    }
    return out;
}

}  // namespace

/// Maps each character to upper case, and the characters that a label cannot have to '_'.
std::array<char, 11> fat_label_field(std::string_view text) {
    std::array<char, 11> out{};
    out.fill(' ');
    for (usize i = 0; i < std::min<usize>(text.size(), 11); ++i) {
        const char c = upper(text[i]);
        out[i] =
            static_cast<unsigned char>(c) < 0x20 || std::string_view("\\/:*?\"<>|.").find(c) != std::string_view::npos
                ? '_'
                : c;
    }
    return out;
}

/// One name in a folder: its entries, its short entry and its values.
struct FatEditor::Found {
    std::vector<u64> slots;     ///< The byte offsets of the long name entries and of the short entry (last).
    std::u16string name;        ///< The long name, else the 8.3 name.
    std::u16string short_name;  ///< The 8.3 name.
    u8 attributes{0};           ///< The attributes.
    u32 cluster{0};             ///< The first cluster.
    u32 size{0};                ///< The size in bytes.
};

/// Reads the BPB, finds the kind of FAT from the count of clusters and reads the first (or the active) FAT.
Result<std::unique_ptr<FatEditor>> FatEditor::open(RawDrive& drive, u64 offset, u64 bytes) {
    const u32 unit = drive.sector_size();
    std::vector<u8> first(std::max<u32>(unit, 512));
    if (bytes < first.size()) {
        return fail(ErrorCode::parse, "The volume is too small for FAT");
    }
    if (auto r = drive.read(offset, first); !r.ok()) {
        return r.error();
    }
    const u8* b = first.data();
    std::unique_ptr<FatEditor> e(new FatEditor(drive, offset));
    e->sector_bytes_ = get16(b + 11);
    e->cluster_sectors_ = b[13];
    e->reserved_ = get16(b + 14);
    e->fats_ = b[16];
    e->root_entries_ = get16(b + 17);
    u32 total = get16(b + 19);
    if (total == 0) {
        total = get32(b + 32);
    }
    e->fat_sectors_ = get16(b + 22);
    const bool fat32_bpb = e->fat_sectors_ == 0;
    if (fat32_bpb) {
        e->fat_sectors_ = get32(b + 36);
        e->root_cluster_ = get32(b + 44);
        e->fsinfo_ = get16(b + 48);
        const u32 flags = get16(b + 40);
        e->mirror_ = (flags & 0x80U) == 0;
        e->active_fat_ = e->mirror_ ? 0 : flags & 0x0FU;
    }
    const u32 sb = e->sector_bytes_;
    if (sb < 512 || sb > 4096 || (sb & (sb - 1)) != 0 || e->cluster_sectors_ == 0 || e->reserved_ == 0 ||
        e->fats_ == 0 || (e->cluster_sectors_ & (e->cluster_sectors_ - 1)) != 0 || e->fat_sectors_ == 0 ||
        b[510] != 0x55 || b[511] != 0xAA) {
        return fail(ErrorCode::parse, "The volume has no FAT boot sector");
    }
    if (sb % unit != 0) {
        return fail(ErrorCode::unsupported, "The FAT sectors are smaller than the sectors of the drive");
    }
    const u64 root_sectors = (u64{e->root_entries_} * kEntry + sb - 1) / sb;
    const u64 meta = e->reserved_ + u64{e->fats_} * e->fat_sectors_ + root_sectors;
    if (total <= meta || u64{total} * sb > bytes || e->active_fat_ >= e->fats_) {
        return fail(ErrorCode::parse, "The FAT boot sector gives a size that does not fit the volume");
    }
    e->clusters_ = static_cast<u32>((total - meta) / e->cluster_sectors_);
    e->bits_ = e->clusters_ < 4085 ? 12 : e->clusters_ < 65525 ? 16 : 32;
    if ((e->bits_ == 32) != fat32_bpb || (e->bits_ == 32 && (e->root_cluster_ < 2 || e->root_entries_ != 0))) {
        return fail(ErrorCode::parse, "The FAT boot sector does not match the cluster count");
    }
    const u64 fat_need = e->bits_ == 12   ? (u64{e->clusters_ + 2} * 3 + 1) / 2
                         : e->bits_ == 16 ? u64{e->clusters_ + 2} * 2
                                          : u64{e->clusters_ + 2} * 4;
    if (u64{e->fat_sectors_} * sb < fat_need) {
        return fail(ErrorCode::parse, "The FAT is too small for the clusters of the volume");
    }
    e->boot_.assign(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(sb <= first.size() ? sb : 512));
    if (e->boot_.size() < sb) {
        e->boot_.resize(sb);
        if (auto r = drive.read(offset, e->boot_); !r.ok()) {
            return r.error();
        }
    }
    e->fat_.resize(static_cast<usize>(fat_need));
    std::vector<u8> fat_read(static_cast<usize>((fat_need + sb - 1) / sb * sb));
    const u64 fat_at = offset + (e->reserved_ + u64{e->active_fat_} * e->fat_sectors_) * sb;
    if (auto r = drive.read(fat_at, fat_read); !r.ok()) {
        return r.error();
    }
    std::copy_n(fat_read.begin(), e->fat_.size(), e->fat_.begin());
    e->fat_dirty_.assign(static_cast<usize>((fat_need + sb - 1) / sb), false);
    for (u32 c = 2; c < e->clusters_ + 2; ++c) {
        e->free_ += e->fat_get(c) == 0 ? 1U : 0U;
    }
    return e;
}

/// Names the kind of FAT.
std::string FatEditor::file_system() const {
    return "FAT" + std::to_string(bits_);
}

/// Multiplies the free clusters by the cluster size.
u64 FatEditor::free_bytes() const {
    return u64{free_} * cluster_sectors_ * sector_bytes_;
}

/// Reads 12 bits (two entries share three bytes), 16 bits or the low 28 bits of 32.
u32 FatEditor::fat_get(u32 cluster) const noexcept {
    const u8* fat = fat_.data();
    if (bits_ == 12) {
        const usize at = usize{cluster} + cluster / 2;
        const u32 v = get16(fat + at);
        return (cluster & 1U) != 0 ? v >> 4U : v & 0xFFFU;
    }
    if (bits_ == 16) {
        return get16(fat + usize{cluster} * 2);
    }
    return get32(fat + usize{cluster} * 4) & 0x0FFFFFFFU;
}

/// Writes the entry in the FAT in memory and marks the sectors that hold it.
void FatEditor::fat_set(u32 cluster, u32 value) noexcept {
    u8* fat = fat_.data();
    usize at = 0;
    usize width = 2;
    if (bits_ == 12) {
        at = usize{cluster} + cluster / 2;
        u32 v = get16(fat + at);
        v = (cluster & 1U) != 0 ? (v & 0x000FU) | ((value & 0xFFFU) << 4U) : (v & 0xF000U) | (value & 0xFFFU);
        put16(fat + at, v);
    } else if (bits_ == 16) {
        at = usize{cluster} * 2;
        put16(fat + at, value);
    } else {
        at = usize{cluster} * 4;
        width = 4;
        put32(fat + at, (get32(fat + at) & 0xF0000000U) | (value & 0x0FFFFFFFU));
    }
    fat_dirty_[at / sector_bytes_] = true;
    fat_dirty_[(at + width - 1) / sector_bytes_] = true;
}

/// The data area follows the reserved sectors, the FATs and the fixed root folder.
u64 FatEditor::cluster_offset(u32 cluster) const noexcept {
    const u64 root_sectors = (u64{root_entries_} * kEntry + sector_bytes_ - 1) / sector_bytes_;
    const u64 data = (reserved_ + u64{fats_} * fat_sectors_ + root_sectors) * sector_bytes_;
    return data + u64{cluster - 2} * cluster_sectors_ * sector_bytes_;
}

/// FAT12 chains end at FF8h and more, FAT16 at FFF8h and more, FAT32 at FFFFFF8h and more.
bool FatEditor::chain_end(u32 value) const noexcept {
    return bits_ == 12 ? value >= 0xFF8 : bits_ == 16 ? value >= 0xFFF8 : value >= 0x0FFFFFF8;
}

/// The largest value of the entry width.
u32 FatEditor::end_mark() const noexcept {
    return bits_ == 12 ? 0xFFFU : bits_ == 16 ? 0xFFFFU : 0x0FFFFFFFU;
}

/// Follows the links until the end mark.
Result<std::vector<u32>> FatEditor::chain(u32 first) const {
    std::vector<u32> out;
    u32 c = first;
    while (true) {
        if (c < 2 || c >= clusters_ + 2 || out.size() > clusters_) {
            return fail(ErrorCode::parse, "A cluster chain of the FAT is damaged");
        }
        out.push_back(c);
        const u32 next = fat_get(c);
        if (chain_end(next)) {
            return out;
        }
        c = next;
    }
}

/// Takes the free clusters from the cluster after the last allocation, then from the start, and links them.
Result<std::vector<u32>> FatEditor::allocate(u32 count) {
    if (count > free_) {
        return fail(ErrorCode::io, "The disk is full");
    }
    std::vector<u32> out;
    out.reserve(count);
    const u32 end = clusters_ + 2;
    u32 c = next_ >= 2 && next_ < end ? next_ : 2;
    for (u32 seen = 0; seen < clusters_ && out.size() < count; ++seen) {
        if (fat_get(c) == 0) {
            out.push_back(c);
        }
        c = c + 1 < end ? c + 1 : 2;
    }
    if (out.size() < count) {
        return fail(ErrorCode::io, "The disk is full");
    }
    for (usize i = 0; i < out.size(); ++i) {
        fat_set(out[i], i + 1 < out.size() ? out[i + 1] : end_mark());
    }
    free_ -= count;
    next_ = c;
    return out;
}

/// Sets each entry of the chain to 0. A damaged chain is freed up to the damage.
void FatEditor::release(u32 first) {
    u32 c = first;
    u32 steps = 0;
    while (c >= 2 && c < clusters_ + 2 && steps++ <= clusters_) {
        const u32 next = fat_get(c);
        if (next == 0) {
            break;
        }
        fat_set(c, 0);
        ++free_;
        if (chain_end(next)) {
            break;
        }
        c = next;
    }
}

/// The fixed root folder is its area; another folder is its cluster chain.
Result<std::vector<u64>> FatEditor::folder_slots(u32 folder) const {
    std::vector<u64> out;
    if (folder == 0) {
        const u64 root = (reserved_ + u64{fats_} * fat_sectors_) * sector_bytes_;
        for (u32 i = 0; i < root_entries_; ++i) {
            out.push_back(root + u64{i} * kEntry);
        }
        return out;
    }
    auto clusters = chain(folder);
    if (!clusters.ok()) {
        return clusters.error();
    }
    const u64 per = u64{cluster_sectors_} * sector_bytes_ / kEntry;
    out.reserve(static_cast<usize>(per * clusters.value().size()));
    for (const u32 c : clusters.value()) {
        for (u64 i = 0; i < per; ++i) {
            out.push_back(cluster_offset(c) + i * kEntry);
        }
    }
    return out;
}

/// Finds the sector of the entry in the cache, or reads it.
Result<u8*> FatEditor::entry_at(u64 at) const {
    const u64 sector = at / sector_bytes_;
    if (sector == last_index_) {
        return last_bytes_ + (at % sector_bytes_);
    }
    auto it = sectors_.find(sector);
    if (it == sectors_.end()) {
        Sector s;
        s.bytes.resize(sector_bytes_);
        if (auto r = drive_.read(offset_ + sector * sector_bytes_, s.bytes); !r.ok()) {
            return r.error();
        }
        it = sectors_.emplace(sector, std::move(s)).first;
    }
    last_index_ = sector;
    last_bytes_ = it->second.bytes.data();
    return last_bytes_ + (at % sector_bytes_);
}

/// Marks the cached sector of the entry.
void FatEditor::touch(u64 at) {
    const auto it = sectors_.find(at / sector_bytes_);
    if (it != sectors_.end() && !it->second.dirty) {
        it->second.dirty = true;
        dirty_.push_back(it->first);
    }
}

/// Reads the long name entries before each short entry. A long name with a bad checksum or order is not used.
Result<std::vector<FatEditor::Found>> FatEditor::entries(u32 folder) const {
    auto slots = folder_slots(folder);
    if (!slots.ok()) {
        return slots.error();
    }
    std::vector<Found> out;
    std::vector<u64> pending;
    std::vector<std::u16string> parts;
    u8 sum = 0;
    usize expect = 0;
    for (const u64 at : slots.value()) {
        auto got = entry_at(at);
        if (!got.ok()) {
            return got.error();
        }
        const u8* e = got.value();
        if (e[0] == 0x00) {
            break;
        }
        if (e[0] == kDeleted) {
            pending.clear();
            parts.clear();
            continue;
        }
        if (e[11] == kLongName) {
            const usize order = e[0] & 0x1FU;
            if ((e[0] & 0x40U) != 0) {
                pending.clear();
                parts.assign(order, std::u16string{});
                sum = e[13];
                expect = order;
            }
            if (order == 0 || order != expect || order > parts.size() || e[13] != sum) {
                pending.clear();
                parts.clear();
                continue;
            }
            std::u16string part;
            for (const usize p : kLongPlace) {
                part += static_cast<char16_t>(get16(e + p));
            }
            parts[order - 1] = part;
            pending.push_back(at);
            --expect;
            continue;
        }
        Found f;
        f.short_name = short_text(e);
        f.attributes = e[11];
        f.cluster = get16(e + 26) | (bits_ == 32 ? get16(e + 20) << 16U : 0U);
        f.size = get32(e + 28);
        std::array<char, 11> raw{};
        std::memcpy(raw.data(), e, 11);
        if (!parts.empty() && expect == 0 && fat_short_name_checksum(raw) == sum) {
            std::u16string name;
            for (const auto& p : parts) {
                name += p;
            }
            const auto end = name.find(u'\0');
            f.name = end == std::u16string::npos ? name : name.substr(0, end);
            f.slots = pending;
        } else {
            f.name = f.short_name;
        }
        f.slots.push_back(at);
        pending.clear();
        parts.clear();
        if ((f.attributes & kVolume) == 0 && f.short_name != u"." && f.short_name != u"..") {
            out.push_back(std::move(f));
        }
    }
    return out;
}

/// Walks the folders of the path from the root.
Result<std::pair<u32, std::string>> FatEditor::parent_of(std::string_view path) const {
    const auto names = split_path(path);
    if (names.empty()) {
        return fail(ErrorCode::invalid_argument, "The path names the root folder");
    }
    u32 folder = root();
    for (usize i = 0; i + 1 < names.size(); ++i) {
        auto found = lookup(folder, names[i]);
        if (!found.ok()) {
            return fail(ErrorCode::not_found, "The folder " + names[i] + " is not on the disk");
        }
        if ((found.value().attributes & kFolder) == 0) {
            return fail(ErrorCode::not_found, names[i] + " is a file, not a folder");
        }
        folder = found.value().cluster == 0 ? root() : found.value().cluster;
    }
    return std::pair<u32, std::string>{folder, names.back()};
}

/// Compares the name with the long name and the 8.3 name of each entry.
Result<FatEditor::Found> FatEditor::lookup(u32 folder, std::string_view name) const {
    auto list = entries(folder);
    if (!list.ok()) {
        return list.error();
    }
    const std::u16string want = udf::utf8_to_utf16(name);
    for (auto& f : list.value()) {
        if (same_name(f.name, want) || same_name(f.short_name, want)) {
            return std::move(f);
        }
    }
    return fail(ErrorCode::not_found, std::string(name) + " is not on the disk");
}

/// Makes a unique short name, finds a run of free entries (extending a subfolder) and writes the entries.
Result<u64> FatEditor::write_entry(u32 folder, std::string_view name, u8 attributes, u32 cluster, u32 size,
                                   const DateTime& modified) {
    auto list = entries(folder);
    if (!list.ok()) {
        return list.error();
    }
    std::set<std::u16string> used;
    for (const auto& f : list.value()) {
        std::u16string s = f.short_name;
        std::transform(s.begin(), s.end(), s.begin(), upper16);
        used.insert(s);
    }
    std::string upper_name(name);
    std::transform(upper_name.begin(), upper_name.end(), upper_name.begin(), upper);
    const bool needs_long = fat_needs_long_name(upper_name) || upper_name != name;
    std::array<char, 11> short_name = fat_short_name(name, 0);
    // A name that is a valid 8.3 name in upper case keeps that short name without a tail, as Windows does.
    const bool case_only = needs_long && !fat_needs_long_name(upper_name);
    if (case_only) {
        short_name = fat_short_name(upper_name, 0);
    }
    if (needs_long && (!case_only || used.count(short_text(reinterpret_cast<const u8*>(short_name.data()))) != 0)) {
        // A short name with a "~n" tail that no other entry has.
        for (u32 tail = 1;; ++tail) {
            short_name = fat_short_name(name, tail);
            if (used.count(short_text(reinterpret_cast<const u8*>(short_name.data()))) == 0) {
                break;
            }
            if (tail > 999999) {
                return fail(ErrorCode::io, "No short name is free in the folder");
            }
        }
    }
    const std::u16string utf16 = udf::utf8_to_utf16(name);
    const usize longs = needs_long ? (utf16.size() + kLongChars - 1) / kLongChars : 0;
    const usize need = longs + 1;
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto slots = folder_slots(folder);
        if (!slots.ok()) {
            return slots.error();
        }
        const auto& s = slots.value();
        usize run = 0;
        for (usize i = 0; i < s.size(); ++i) {
            auto got = entry_at(s[i]);
            if (!got.ok()) {
                return got.error();
            }
            const u8 first = got.value()[0];
            run = first == 0x00 || first == kDeleted ? run + 1 : 0;
            if (run < need) {
                continue;
            }
            const usize start = i + 1 - need;
            const u8 sum = fat_short_name_checksum(short_name);
            for (usize k = 0; k < longs; ++k) {
                auto slot = entry_at(s[start + k]);
                if (!slot.ok()) {
                    return slot.error();
                }
                u8* e = slot.value();
                const usize part = longs - k;
                std::memset(e, 0, kEntry);
                e[0] = static_cast<u8>(part | (k == 0 ? 0x40U : 0U));
                e[11] = kLongName;
                e[13] = sum;
                for (usize c = 0; c < kLongChars; ++c) {
                    const usize at = (part - 1) * kLongChars + c;
                    const u32 v = at < utf16.size() ? utf16[at] : at == utf16.size() ? 0U : 0xFFFFU;
                    put16(e + kLongPlace[c], v);
                }
                touch(s[start + k]);
            }
            auto slot = entry_at(s[start + longs]);
            if (!slot.ok()) {
                return slot.error();
            }
            u8* e = slot.value();
            std::memset(e, 0, kEntry);
            std::memcpy(e, short_name.data(), 11);
            if (e[0] == kDeleted) {
                e[0] = 0x05;
            }
            e[11] = attributes;
            put_dates_and_cluster(e, modified, cluster);
            put32(e + 28, size);
            touch(s[start + longs]);
            return s[start + longs];
        }
        if (folder == 0) {
            return fail(ErrorCode::io, "The root folder is full");
        }
        // Add a cleared cluster to the end of the folder.
        auto clusters = chain(folder);
        if (!clusters.ok()) {
            return clusters.error();
        }
        auto more = allocate(1);
        if (!more.ok()) {
            return more.error();
        }
        fat_set(clusters.value().back(), more.value().front());
        if (auto r = clear_cluster(more.value().front()); !r.ok()) {
            return r.error();
        }
    }
    return fail(ErrorCode::io, "The folder is full");
}

/// Writes E5h in the first byte of each entry of the name.
Result<void> FatEditor::erase_entry(const Found& found) {
    for (const u64 at : found.slots) {
        auto e = entry_at(at);
        if (!e.ok()) {
            return e.error();
        }
        e.value()[0] = kDeleted;
        touch(at);
    }
    return {};
}

/// Fills the cluster with zeros in the cache: a new folder cluster is read through it right after.
Result<void> FatEditor::clear_cluster(u32 cluster) {
    const u64 at = cluster_offset(cluster);
    for (u32 s = 0; s < cluster_sectors_; ++s) {
        Sector& sector = sectors_[at / sector_bytes_ + s];
        sector.bytes.assign(sector_bytes_, 0);
        if (!sector.dirty) {
            sector.dirty = true;
            dirty_.push_back(at / sector_bytes_ + s);
        }
    }
    return {};
}

/// Writes each run of next clusters with writes of up to 4 MiB; the end of the last cluster becomes zero.
Result<void> FatEditor::write_data(const std::vector<u32>& clusters, u64 size, const FileDataReader& read,
                                   const AddFileOptions& options) {
    const u64 cluster_bytes = u64{cluster_sectors_} * sector_bytes_;
    const u64 per_chunk = std::max<u64>(1, kWriteChunk / cluster_bytes);
    std::vector<u8> buffer;
    u64 done = 0;
    usize i = 0;
    while (i < clusters.size()) {
        if (options.cancel != nullptr && options.cancel->load()) {
            return fail(ErrorCode::conflict, "The copy was stopped");
        }
        usize n = 1;
        while (i + n < clusters.size() && n < per_chunk && clusters[i + n] == clusters[i] + n) {
            ++n;
        }
        buffer.assign(static_cast<usize>(n * cluster_bytes), 0);
        const u64 take = std::min<u64>(buffer.size(), size - done);
        if (take > 0) {
            if (auto r = read(done, std::span<u8>(buffer).first(static_cast<usize>(take))); !r.ok()) {
                return r;
            }
        }
        if (auto r = drive_.write(offset_ + cluster_offset(clusters[i]), buffer); !r.ok()) {
            return r;
        }
        done += take;
        i += n;
        if (options.progress) {
            options.progress(size == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(size));
        }
    }
    return {};
}

/// Checks the name, takes the clusters, writes the data, then the FAT and the entries.
Result<void> FatEditor::add_file(std::string_view path, u64 size, const FileDataReader& read,
                                 const AddFileOptions& options) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    const auto& [folder, name] = parent.value();
    if (bad_name(name)) {
        return fail(ErrorCode::invalid_argument, "The name " + name + " is not valid on FAT");
    }
    if (size > 0xFFFFFFFFU) {
        return fail(ErrorCode::invalid_argument, "A FAT file must be smaller than 4 GiB");
    }
    if (auto old = lookup(folder, name); old.ok()) {
        if (!options.replace || (old.value().attributes & kFolder) != 0) {
            return fail(ErrorCode::conflict, name + " is on the disk already");
        }
        if (auto r = remove_now(path); !r.ok()) {
            return r;
        }
    }
    const u64 cluster_bytes = u64{cluster_sectors_} * sector_bytes_;
    const auto count = static_cast<u32>((size + cluster_bytes - 1) / cluster_bytes);
    std::vector<u32> clusters;
    if (count > 0) {
        auto got = allocate(count);
        if (!got.ok()) {
            return got.error();
        }
        clusters = std::move(got).value();
    }
    auto wrote = write_data(clusters, size, read, options);
    Result<u64> entry = wrote.ok() ? write_entry(folder, name, kArchive, clusters.empty() ? 0 : clusters.front(),
                                                 static_cast<u32>(size), options.modified)
                                   : Result<u64>(wrote.error());
    if (!entry.ok()) {
        if (!clusters.empty()) {
            release(clusters.front());
        }
        (void)flush();
        return entry.error();
    }
    return flush();
}

/// Makes each missing folder of the path (or only the last one) with "." and "..".
Result<void> FatEditor::make_folder(std::string_view path, const DateTime& modified, bool parents) {
    const auto names = split_path(path);
    if (names.empty()) {
        return {};
    }
    u32 folder = root();
    for (usize i = 0; i < names.size(); ++i) {
        const bool last = i + 1 == names.size();
        auto found = lookup(folder, names[i]);
        if (found.ok()) {
            if ((found.value().attributes & kFolder) == 0) {
                return fail(ErrorCode::conflict, names[i] + " is a file, not a folder");
            }
            folder = found.value().cluster == 0 ? root() : found.value().cluster;
            continue;
        }
        if (!last && !parents) {
            return fail(ErrorCode::not_found, "The folder " + names[i] + " is not on the disk");
        }
        if (bad_name(names[i])) {
            return fail(ErrorCode::invalid_argument, "The name " + names[i] + " is not valid on FAT");
        }
        auto got = allocate(1);
        if (!got.ok()) {
            return got.error();
        }
        const u32 cluster = got.value().front();
        if (auto r = clear_cluster(cluster); !r.ok()) {
            return r;
        }
        for (u32 k = 0; k < 2; ++k) {
            const u64 at = cluster_offset(cluster) + u64{k} * kEntry;
            auto slot = entry_at(at);
            if (!slot.ok()) {
                return slot.error();
            }
            u8* e = slot.value();
            std::memset(e, ' ', 11);
            e[0] = '.';
            if (k == 1) {
                e[1] = '.';
            }
            e[11] = kFolder;
            // ".." of a folder in the root folder is 0, also on FAT32.
            put_dates_and_cluster(e, modified, k == 0 ? cluster : (folder == root() ? 0 : folder));
            touch(at);
        }
        if (auto w = write_entry(folder, names[i], kFolder, cluster, 0, modified); !w.ok()) {
            release(cluster);
            (void)flush();
            return w.error();
        }
        folder = cluster;
    }
    return flush();
}

/// Deletes the path, then writes the changes.
Result<void> FatEditor::remove(std::string_view path) {
    if (auto r = remove_now(path); !r.ok()) {
        return r;
    }
    return flush();
}

/// Deletes the files and folders inside a folder first, then the entry, then frees the clusters.
Result<void> FatEditor::remove_now(std::string_view path) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    auto found = lookup(parent.value().first, parent.value().second);
    if (!found.ok()) {
        return found.error();
    }
    const Found f = std::move(found).value();
    if ((f.attributes & kFolder) != 0 && f.cluster != 0) {
        auto inside = entries(f.cluster);
        if (!inside.ok()) {
            return inside.error();
        }
        std::string base(path);
        while (!base.empty() && base.back() == '/') {
            base.pop_back();
        }
        for (const auto& child : inside.value()) {
            if (auto r = remove_now(base + "/" + utf8_of(child.name)); !r.ok()) {
                return r;
            }
        }
    }
    if (auto r = erase_entry(f); !r.ok()) {
        return r;
    }
    if (f.cluster != 0) {
        release(f.cluster);
    }
    return {};
}

/// Writes the new entries first, then deletes the old ones; a folder keeps its ".." link and the dates stay.
Result<void> FatEditor::rename(std::string_view path, std::string_view new_name) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    const u32 folder = parent.value().first;
    auto found = lookup(folder, parent.value().second);
    if (!found.ok()) {
        return found.error();
    }
    if (bad_name(new_name)) {
        return fail(ErrorCode::invalid_argument, "The name " + std::string(new_name) + " is not valid on FAT");
    }
    if (auto other = lookup(folder, new_name); other.ok() && other.value().slots.back() != found.value().slots.back()) {
        return fail(ErrorCode::conflict, std::string(new_name) + " is on the disk already");
    }
    const Found f = std::move(found).value();
    std::array<u8, kEntry> keep{};
    std::vector<u8> first_bytes;
    for (const u64 at : f.slots) {
        auto e = entry_at(at);
        if (!e.ok()) {
            return e.error();
        }
        first_bytes.push_back(e.value()[0]);
        if (at == f.slots.back()) {
            std::memcpy(keep.data(), e.value(), kEntry);
        }
    }
    if (auto r = erase_entry(f); !r.ok()) {
        return r;
    }
    auto w = write_entry(folder, new_name, f.attributes, f.cluster, f.size, {});
    if (!w.ok()) {
        // Put the old entries back.
        for (usize i = 0; i < f.slots.size(); ++i) {
            auto e = entry_at(f.slots[i]);
            if (e.ok()) {
                e.value()[0] = first_bytes[i];
                touch(f.slots[i]);
            }
        }
        (void)flush();
        return w.error();
    }
    // Keep the dates, the case bits and the cluster of the old entry.
    if (auto e = entry_at(w.value()); e.ok()) {
        std::memcpy(e.value() + 12, keep.data() + 12, 16);
        touch(w.value());
    }
    return flush();
}

/// Writes the label field of the boot sector and the volume entry of the root folder.
Result<void> FatEditor::set_label(std::string_view label) {
    const auto field = fat_label_field(label.empty() ? std::string_view("NO NAME") : label);
    const usize sig = bits_ == 32 ? 66 : 38;
    if (boot_[sig] == 0x29) {
        std::memcpy(boot_.data() + sig + 5, field.data(), 11);
        boot_dirty_ = true;
    }
    auto slots = folder_slots(root());
    if (!slots.ok()) {
        return slots.error();
    }
    for (const u64 at : slots.value()) {
        auto got = entry_at(at);
        if (!got.ok()) {
            return got.error();
        }
        u8* e = got.value();
        if (e[0] == 0x00) {
            break;
        }
        if (e[0] != kDeleted && e[11] != kLongName && (e[11] & kVolume) != 0) {
            if (label.empty()) {
                e[0] = kDeleted;
            } else {
                std::memcpy(e, field.data(), 11);
            }
            touch(at);
            return flush();
        }
    }
    if (label.empty()) {
        return flush();
    }
    for (const u64 at : slots.value()) {
        auto got = entry_at(at);
        if (!got.ok()) {
            return got.error();
        }
        u8* e = got.value();
        if (e[0] == 0x00 || e[0] == kDeleted) {
            std::memset(e, 0, kEntry);
            std::memcpy(e, field.data(), 11);
            e[11] = kVolume;
            touch(at);
            return flush();
        }
    }
    return fail(ErrorCode::io, "The root folder is full");
}

/// Copies the jump and the code around the BPB (FAT32 has a longer BPB).
Result<void> FatEditor::set_boot_sector(std::span<const u8> sector) {
    if (sector.size() != 512 || sector[510] != 0x55 || sector[511] != 0xAA) {
        return fail(ErrorCode::invalid_argument, "A boot sector has 512 bytes and ends with 55h AAh");
    }
    const usize code = bits_ == 32 ? 90 : 62;
    std::copy_n(sector.begin(), 3, boot_.begin());
    std::copy(sector.begin() + static_cast<std::ptrdiff_t>(code), sector.end(),
              boot_.begin() + static_cast<std::ptrdiff_t>(code));
    boot_dirty_ = true;
    return flush();
}

/// Writes the changed FAT sectors to each FAT copy (only the active FAT when mirroring is off), the changed
/// directory sectors, the boot sector and the FSInfo counts.
Result<void> FatEditor::flush() {
    const u64 sb = sector_bytes_;
    std::vector<u8> sector(static_cast<usize>(sb));
    for (usize s = 0; s < fat_dirty_.size(); ++s) {
        if (!fat_dirty_[s]) {
            continue;
        }
        std::fill(sector.begin(), sector.end(), u8{0});
        const usize from = s * static_cast<usize>(sb);
        const usize n = std::min<usize>(static_cast<usize>(sb), fat_.size() - from);
        // The bytes after the last entry keep their values on the drive.
        if (n < sb) {
            const u64 at = offset_ + (reserved_ + u64{active_fat_} * fat_sectors_ + s) * sb;
            if (auto r = drive_.read(at, sector); !r.ok()) {
                return r;
            }
        }
        std::copy_n(fat_.begin() + static_cast<std::ptrdiff_t>(from), n, sector.begin());
        for (u32 f = 0; f < fats_; ++f) {
            if (!mirror_ && f != active_fat_) {
                continue;
            }
            const u64 at = offset_ + (reserved_ + u64{f} * fat_sectors_ + s) * sb;
            if (auto r = drive_.write(at, sector); !r.ok()) {
                return r;
            }
        }
        fat_dirty_[s] = false;
    }
    std::sort(dirty_.begin(), dirty_.end());
    for (const u64 index : dirty_) {
        Sector& cached = sectors_.at(index);
        if (auto r = drive_.write(offset_ + index * sb, cached.bytes); !r.ok()) {
            return r;
        }
        cached.dirty = false;
    }
    dirty_.clear();
    if (boot_dirty_) {
        if (auto r = drive_.write(offset_, boot_); !r.ok()) {
            return r;
        }
        if (bits_ == 32 && get16(boot_.data() + 50) != 0 && get16(boot_.data() + 50) < reserved_) {
            if (auto r = drive_.write(offset_ + get16(boot_.data() + 50) * sb, boot_); !r.ok()) {
                return r;
            }
        }
        boot_dirty_ = false;
    }
    if (bits_ == 32 && fsinfo_ != 0 && fsinfo_ < reserved_) {
        if (auto r = drive_.read(offset_ + fsinfo_ * sb, sector); !r.ok()) {
            return r;
        }
        if (get32(sector.data()) == 0x41615252 && get32(sector.data() + 484) == 0x61417272) {
            put32(sector.data() + 488, free_);
            put32(sector.data() + 492, next_);
            if (auto r = drive_.write(offset_ + fsinfo_ * sb, sector); !r.ok()) {
                return r;
            }
        }
    }
    if (sectors_.size() > 4096) {
        sectors_.clear();
        last_index_ = ~u64{0};
        last_bytes_ = nullptr;
    }
    return drive_.flush();
}

}  // namespace dc::fs::detail
