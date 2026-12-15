// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// FAT12 and FAT16 images in memory, from the public Microsoft FAT description: the BIOS parameter block, the 12-bit
// and 16-bit FAT entries, the fixed root folder, the 32-byte directory entries and the long name entries. The BPB
// values of the floppy formats are the public values of the standard IBM PC and DMF formats.

#include <deckcast/fs/fat_image.hpp>

#include <deckcast/fs/fat32.hpp>

#include "udf_descriptors.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>

namespace dc::fs {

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
constexpr u8 kLongName = 0x0F;
/// The first byte of a deleted entry.
constexpr u8 kDeleted = 0xE5;

/// The standard formats. The values come from the public BPB tables of the IBM PC floppy formats and of DMF.
/// Tells if a size is 4 GiB or more. A 32-bit size cannot be, and its build gets no check (GCC warns on a check that
/// is always false).
template <class T>
bool over_4_gib(T size) {
    if constexpr (sizeof(T) > 4) {
        return size > T{0xFFFFFFFFU};
    } else {
        return false;
    }
}

constexpr std::array<FloppyFormat, 21> kFormats{{
    {"160 KB", 40, 1, 8, 0xFE, 1, 64, 1},       {"180 KB", 40, 1, 9, 0xFC, 1, 64, 2},
    {"200 KB", 40, 1, 10, 0xF0, 2, 64, 1},      {"205 KB", 41, 1, 10, 0xF0, 2, 64, 1},
    {"320 KB", 40, 2, 8, 0xFF, 2, 112, 1},      {"360 KB", 40, 2, 9, 0xFD, 2, 112, 2},
    {"400 KB", 40, 2, 10, 0xF0, 2, 112, 2},     {"410 KB", 41, 2, 10, 0xF0, 2, 112, 2},
    {"720 KB", 80, 2, 9, 0xF9, 2, 112, 3},      {"800 KB", 80, 2, 10, 0xF0, 2, 112, 3},
    {"820 KB", 82, 2, 10, 0xF0, 2, 112, 3},     {"1.2 MB", 80, 2, 15, 0xF9, 1, 224, 7},
    {"1.44 MB", 80, 2, 18, 0xF0, 1, 224, 9},    {"1.48 MB", 82, 2, 18, 0xF0, 1, 224, 9},
    {"1.6 MB", 80, 2, 20, 0xF0, 1, 224, 10},    {"1.64 MB", 82, 2, 20, 0xF0, 1, 224, 10},
    {"DMF 1.68 MB", 80, 2, 21, 0xF0, 4, 16, 3}, {"DMF 1.68 MB (1 KB clusters)", 80, 2, 21, 0xF0, 2, 16, 5},
    {"1.68 MB", 80, 2, 21, 0xF0, 1, 224, 10},   {"1.72 MB", 82, 2, 21, 0xF0, 1, 224, 10},
    {"2.88 MB", 80, 2, 36, 0xF0, 2, 240, 9},
}};

/// The boot code at byte 3Eh: it prints the message at 7C60h with INT 10h, waits for a key with INT 16h, then
/// gives the boot to the next device with INT 18h.
constexpr std::array<u8, 34> kBootCode{
    0xFA, 0x31, 0xC0, 0x8E, 0xD8, 0x8E, 0xD0, 0xBC, 0x00, 0x7C, 0xFB, 0xBE, 0x60, 0x7C,  // set up, SI = message
    0xAC, 0x08, 0xC0, 0x74, 0x09, 0xB4, 0x0E, 0xBB, 0x07, 0x00, 0xCD, 0x10, 0xEB, 0xF2,  // print loop
    0x30, 0xE4, 0xCD, 0x16, 0xCD, 0x18,                                                  // key, next device
};
/// The message of the boot code, at byte 60h.
constexpr std::string_view kBootMessage = "Not a system disk. Press a key to start from the next device.\r\n";

/// Gives a 16-bit little-endian value.
u32 get16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8);
}

/// Gives a 32-bit little-endian value.
u32 get32(const u8* p) noexcept {
    return get16(p) | (get16(p + 2) << 16);
}

/// Puts a 16-bit little-endian value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
}

/// Puts a 32-bit little-endian value.
void put32(u8* p, u32 v) noexcept {
    put16(p, v & 0xFFFF);
    put16(p + 2, v >> 16);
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
        return (1U << 5) | 1U;
    }
    if (d.year > 2107) {
        return (127U << 9) | (12U << 5) | 31U;
    }
    return (static_cast<u32>(d.year - 1980) << 9) | (static_cast<u32>(std::clamp(d.month, 1, 12)) << 5) |
           static_cast<u32>(std::clamp(d.day, 1, 31));
}

/// Gives the FAT time of a date: the hours, the minutes and the seconds divided by 2.
u32 fat_time(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980 || d.year > 2107) {
        return 0;
    }
    return (static_cast<u32>(std::clamp(d.hour, 0, 23)) << 11) | (static_cast<u32>(std::clamp(d.minute, 0, 59)) << 5) |
           static_cast<u32>(std::clamp(d.second, 0, 59) / 2);
}

/// Gives a volume label of 11 characters in upper case, padded with spaces.
std::array<char, 11> label_field(std::string_view text) {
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

}  // namespace

/// One name in a folder: its entries, its short entry and its values.
struct FatImage::Found {
    std::vector<u64> slots;     ///< The byte offsets of the long name entries and of the short entry (last).
    std::u16string name;        ///< The long name, else the 8.3 name.
    std::u16string short_name;  ///< The 8.3 name.
    u8 attributes{0};           ///< The attributes.
    u32 cluster{0};             ///< The first cluster.
    u32 size{0};                ///< The size in bytes.
};

/// Gives the table.
std::span<const FloppyFormat> floppy_formats() noexcept {
    return kFormats;
}

/// Compares the size with each format.
const FloppyFormat* find_floppy_format(u64 bytes) noexcept {
    const auto it =
        std::find_if(kFormats.begin(), kFormats.end(), [bytes](const FloppyFormat& f) { return f.bytes() == bytes; });
    return it == kFormats.end() ? nullptr : &*it;
}

/// Compares the name of each format with the name.
const FloppyFormat* find_floppy_format(std::string_view name) noexcept {
    const auto it =
        std::find_if(kFormats.begin(), kFormats.end(), [name](const FloppyFormat& f) { return f.name == name; });
    return it == kFormats.end() ? nullptr : &*it;
}

/// Writes the boot sector, the first FAT entries of both FATs and the label entry.
Result<std::vector<u8>> make_floppy_image(const FloppyFormat& format, const FloppyOptions& options) {
    if (format.sectors() == 0 || format.sectors_per_cluster == 0 || format.root_entries == 0 ||
        format.fat_sectors == 0 || format.root_entries % 16 != 0) {
        return fail(ErrorCode::invalid_argument, "The floppy format is not valid");
    }
    std::vector<u8> img(static_cast<usize>(format.bytes()), 0);
    u8* b = img.data();
    b[0] = 0xEB;
    b[1] = 0x3C;
    b[2] = 0x90;
    std::string oem = options.oem.substr(0, 8);
    oem.resize(8, ' ');
    std::memcpy(b + 3, oem.data(), 8);
    put16(b + 11, 512);
    b[13] = format.sectors_per_cluster;
    put16(b + 14, 1);
    b[16] = 2;
    put16(b + 17, format.root_entries);
    put16(b + 19, format.sectors());
    b[21] = format.media;
    put16(b + 22, format.fat_sectors);
    put16(b + 24, format.sectors_per_track);
    put16(b + 26, format.heads);
    put32(b + 28, 0);
    put32(b + 32, 0);
    b[36] = 0x00;
    b[38] = 0x29;
    put32(b + 39, options.volume_id);
    const auto label = label_field(options.label.empty() ? std::string_view("NO NAME") : options.label);
    std::memcpy(b + 43, label.data(), 11);
    std::memcpy(b + 54, "FAT12   ", 8);
    std::copy(kBootCode.begin(), kBootCode.end(), b + 0x3E);
    std::copy(kBootMessage.begin(), kBootMessage.end(), b + 0x60);
    b[510] = 0x55;
    b[511] = 0xAA;
    for (u32 f = 0; f < 2; ++f) {
        u8* fat = b + 512 + usize{f} * format.fat_sectors * 512;
        fat[0] = format.media;
        fat[1] = 0xFF;
        fat[2] = 0xFF;
    }
    if (!options.label.empty()) {
        u8* root = b + 512 + usize{2} * format.fat_sectors * 512;
        std::memcpy(root, label.data(), 11);
        root[11] = kVolume;
    }
    return img;
}

/// Reads the BPB and finds the kind of FAT from the count of clusters.
Result<FatImage> FatImage::open(std::vector<u8> bytes) {
    if (bytes.size() < 512) {
        return fail(ErrorCode::parse, "The image is too small for a FAT volume");
    }
    const u8* b = bytes.data();
    FatImage img;
    img.sector_bytes_ = get16(b + 11);
    img.cluster_sectors_ = b[13];
    img.reserved_ = get16(b + 14);
    img.fats_ = b[16];
    img.root_entries_ = get16(b + 17);
    u32 total = get16(b + 19);
    if (total == 0) {
        total = get32(b + 32);
    }
    img.fat_sectors_ = get16(b + 22);
    if (img.sector_bytes_ == 0 || img.cluster_sectors_ == 0 || img.reserved_ == 0 || img.fats_ == 0 ||
        (img.cluster_sectors_ & (img.cluster_sectors_ - 1)) != 0) {
        return fail(ErrorCode::parse, "The image has no FAT boot sector");
    }
    if (img.fat_sectors_ == 0) {
        return fail(ErrorCode::unsupported, "FAT32 volumes cannot be changed yet");
    }
    if (img.sector_bytes_ != 512) {
        return fail(ErrorCode::unsupported, "Only FAT volumes with 512-byte sectors can be changed");
    }
    const u64 root_sectors = (u64{img.root_entries_} * kEntry + 511) / 512;
    const u64 meta = img.reserved_ + u64{img.fats_} * img.fat_sectors_ + root_sectors;
    if (total <= meta || u64{total} * 512 > bytes.size()) {
        return fail(ErrorCode::parse, "The FAT boot sector gives a size that does not fit the image");
    }
    img.clusters_ = static_cast<u32>((total - meta) / img.cluster_sectors_);
    if (img.clusters_ >= 65525) {
        return fail(ErrorCode::unsupported, "FAT32 volumes cannot be changed yet");
    }
    img.fat12_ = img.clusters_ < 4085;
    const u64 fat_need = img.fat12_ ? (u64{img.clusters_ + 2} * 3 + 1) / 2 : u64{img.clusters_ + 2} * 2;
    if (u64{img.fat_sectors_} * 512 < fat_need) {
        return fail(ErrorCode::parse, "The FAT is too small for the clusters of the volume");
    }
    img.bytes_ = std::move(bytes);
    return img;
}

/// Reads 12 bits (two entries share three bytes) or 16 bits of the first FAT.
u32 FatImage::fat_get(u32 cluster) const noexcept {
    const u8* fat = bytes_.data() + usize{reserved_} * 512;
    if (fat12_) {
        const usize at = usize{cluster} + cluster / 2;
        const u32 v = get16(fat + at);
        return (cluster & 1U) != 0 ? v >> 4 : v & 0xFFF;
    }
    return get16(fat + usize{cluster} * 2);
}

/// Writes the entry in each FAT.
void FatImage::fat_set(u32 cluster, u32 value) noexcept {
    for (u32 f = 0; f < fats_; ++f) {
        u8* fat = bytes_.data() + (usize{reserved_} + usize{f} * fat_sectors_) * 512;
        if (fat12_) {
            const usize at = usize{cluster} + cluster / 2;
            u32 v = get16(fat + at);
            v = (cluster & 1U) != 0 ? (v & 0x000F) | ((value & 0xFFF) << 4) : (v & 0xF000) | (value & 0xFFF);
            put16(fat + at, v);
        } else {
            put16(fat + usize{cluster} * 2, value);
        }
    }
}

/// The data area follows the reserved sectors, the FATs and the root folder.
u64 FatImage::cluster_offset(u32 cluster) const noexcept {
    const u64 root_sectors = (u64{root_entries_} * kEntry + 511) / 512;
    const u64 data = (reserved_ + u64{fats_} * fat_sectors_ + root_sectors) * 512;
    return data + u64{cluster - 2} * cluster_sectors_ * 512;
}

/// FAT12 chains end at FF8h and more, FAT16 chains at FFF8h and more.
bool FatImage::chain_end(u32 value) const noexcept {
    return fat12_ ? value >= 0xFF8 : value >= 0xFFF8;
}

/// Follows the links until the end mark.
Result<std::vector<u32>> FatImage::chain(u32 first) const {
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

/// Takes the first free clusters and links them.
Result<std::vector<u32>> FatImage::allocate(u32 count) {
    std::vector<u32> out;
    for (u32 c = 2; c < clusters_ + 2 && out.size() < count; ++c) {
        if (fat_get(c) == 0) {
            out.push_back(c);
        }
    }
    if (out.size() < count) {
        return fail(ErrorCode::io, "The disk is full");
    }
    for (usize i = 0; i < out.size(); ++i) {
        fat_set(out[i], i + 1 < out.size() ? out[i + 1] : (fat12_ ? 0xFFFU : 0xFFFFU));
    }
    return out;
}

/// Sets each entry of the chain to 0. A damaged chain is freed up to the damage.
void FatImage::release(u32 first) {
    u32 c = first;
    u32 steps = 0;
    while (c >= 2 && c < clusters_ + 2 && steps++ <= clusters_) {
        const u32 next = fat_get(c);
        fat_set(c, 0);
        if (chain_end(next) || next == 0) {
            break;
        }
        c = next;
    }
}

/// Counts the free clusters.
u64 FatImage::free_bytes() const {
    u64 free = 0;
    for (u32 c = 2; c < clusters_ + 2; ++c) {
        free += fat_get(c) == 0 ? 1U : 0U;
    }
    return free * cluster_sectors_ * 512;
}

/// The root folder is the fixed area; a subfolder is its cluster chain.
Result<std::vector<u64>> FatImage::folder_slots(u32 folder) const {
    std::vector<u64> out;
    if (folder == 0) {
        const u64 root = (reserved_ + u64{fats_} * fat_sectors_) * 512;
        for (u32 i = 0; i < root_entries_; ++i) {
            out.push_back(root + u64{i} * kEntry);
        }
        return out;
    }
    auto clusters = chain(folder);
    if (!clusters.ok()) {
        return clusters.error();
    }
    const u64 per = u64{cluster_sectors_} * 512 / kEntry;
    for (const u32 c : clusters.value()) {
        for (u64 i = 0; i < per; ++i) {
            out.push_back(cluster_offset(c) + i * kEntry);
        }
    }
    return out;
}

/// Reads the long name entries before each short entry. A long name with a bad checksum or order is not used.
Result<std::vector<FatImage::Found>> FatImage::entries(u32 folder) const {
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
        const u8* e = bytes_.data() + at;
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
        f.cluster = get16(e + 26);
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
Result<std::pair<u32, std::string>> FatImage::parent_of(std::string_view path) const {
    const auto names = split_path(path);
    if (names.empty()) {
        return fail(ErrorCode::invalid_argument, "The path names the root folder");
    }
    u32 folder = 0;
    for (usize i = 0; i + 1 < names.size(); ++i) {
        auto found = lookup(folder, names[i]);
        if (!found.ok()) {
            return fail(ErrorCode::not_found, "The folder " + names[i] + " is not on the disk");
        }
        if ((found.value().attributes & kFolder) == 0) {
            return fail(ErrorCode::not_found, names[i] + " is a file, not a folder");
        }
        folder = found.value().cluster;
    }
    return std::pair<u32, std::string>{folder, names.back()};
}

/// Compares the name with the long name and the 8.3 name of each entry.
Result<FatImage::Found> FatImage::lookup(u32 folder, std::string_view name) const {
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
Result<void> FatImage::write_entry(u32 folder, std::string_view name, u8 attributes, u32 cluster, u32 size,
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
            const u8 first = bytes_[static_cast<usize>(s[i])];
            run = first == 0x00 || first == kDeleted ? run + 1 : 0;
            if (run < need) {
                continue;
            }
            const usize start = i + 1 - need;
            const u8 sum = fat_short_name_checksum(short_name);
            for (usize k = 0; k < longs; ++k) {
                u8* e = bytes_.data() + s[start + k];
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
            }
            u8* e = bytes_.data() + s[start + longs];
            std::memset(e, 0, kEntry);
            std::memcpy(e, short_name.data(), 11);
            if (static_cast<u8>(e[0]) == kDeleted) {
                e[0] = 0x05;
            }
            e[11] = attributes;
            const u32 date = fat_date(modified);
            const u32 time = fat_time(modified);
            put16(e + 14, time);
            put16(e + 16, date);
            put16(e + 18, date);
            put16(e + 22, time);
            put16(e + 24, date);
            put16(e + 26, cluster);
            put32(e + 28, size);
            return {};
        }
        if (folder == 0) {
            return fail(ErrorCode::io, "The root folder is full");
        }
        // Add a cleared cluster to the end of the subfolder.
        auto clusters = chain(folder);
        if (!clusters.ok()) {
            return clusters.error();
        }
        auto more = allocate(1);
        if (!more.ok()) {
            return more.error();
        }
        fat_set(clusters.value().back(), more.value().front());
        std::memset(bytes_.data() + cluster_offset(more.value().front()), 0, usize{cluster_sectors_} * 512);
    }
    return fail(ErrorCode::io, "The folder is full");
}

/// Writes E5h in the first byte of each entry of the name.
void FatImage::erase_entry(const Found& found) {
    for (const u64 at : found.slots) {
        bytes_[static_cast<usize>(at)] = kDeleted;
    }
}

/// Checks the name, takes the clusters, copies the data and writes the entries.
Result<void> FatImage::add_file(std::string_view path, std::span<const u8> data, const DateTime& modified,
                                bool replace) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    const auto& [folder, name] = parent.value();
    if (bad_name(name)) {
        return fail(ErrorCode::invalid_argument, "The name " + name + " is not valid on FAT");
    }
    if (over_4_gib(data.size())) {
        return fail(ErrorCode::invalid_argument, "A FAT file must be smaller than 4 GiB");
    }
    if (auto old = lookup(folder, name); old.ok()) {
        if (!replace || (old.value().attributes & kFolder) != 0) {
            return fail(ErrorCode::conflict, name + " is on the disk already");
        }
        if (auto r = remove(path); !r.ok()) {
            return r;
        }
    }
    const u64 cluster_bytes = u64{cluster_sectors_} * 512;
    const auto count = static_cast<u32>((data.size() + cluster_bytes - 1) / cluster_bytes);
    std::vector<u32> clusters;
    if (count > 0) {
        auto got = allocate(count);
        if (!got.ok()) {
            return got.error();
        }
        clusters = std::move(got).value();
    }
    for (usize i = 0; i < clusters.size(); ++i) {
        u8* dst = bytes_.data() + cluster_offset(clusters[i]);
        const auto from = static_cast<usize>(i * cluster_bytes);
        const usize n = std::min<usize>(static_cast<usize>(cluster_bytes), data.size() - from);
        std::memcpy(dst, data.data() + from, n);
        std::memset(dst + n, 0, static_cast<usize>(cluster_bytes) - n);
    }
    auto written = write_entry(folder, name, 0x20, clusters.empty() ? 0 : clusters.front(),
                               static_cast<u32>(data.size()), modified);
    if (!written.ok() && !clusters.empty()) {
        release(clusters.front());
    }
    return written;
}

/// Makes each missing folder of the path (or only the last one) with "." and "..".
Result<void> FatImage::make_folder(std::string_view path, const DateTime& modified, bool parents) {
    const auto names = split_path(path);
    if (names.empty()) {
        return {};
    }
    u32 folder = 0;
    for (usize i = 0; i < names.size(); ++i) {
        const bool last = i + 1 == names.size();
        auto found = lookup(folder, names[i]);
        if (found.ok()) {
            if ((found.value().attributes & kFolder) == 0) {
                return fail(ErrorCode::conflict, names[i] + " is a file, not a folder");
            }
            folder = found.value().cluster;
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
        u8* d = bytes_.data() + cluster_offset(cluster);
        std::memset(d, 0, usize{cluster_sectors_} * 512);
        const u32 date = fat_date(modified);
        const u32 time = fat_time(modified);
        for (int k = 0; k < 2; ++k) {
            u8* e = d + static_cast<usize>(k) * kEntry;
            std::memset(e, ' ', 11);
            e[0] = '.';
            if (k == 1) {
                e[1] = '.';
            }
            e[11] = kFolder;
            put16(e + 14, time);
            put16(e + 16, date);
            put16(e + 18, date);
            put16(e + 22, time);
            put16(e + 24, date);
            put16(e + 26, k == 0 ? cluster : folder);
        }
        if (auto w = write_entry(folder, names[i], kFolder, cluster, 0, modified); !w.ok()) {
            release(cluster);
            return w;
        }
        folder = cluster;
    }
    return {};
}

/// Deletes the files and folders inside a folder first, then the entry, then frees the clusters.
Result<void> FatImage::remove(std::string_view path) {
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
            std::string child_name;
            // The child name in UTF-8, from UTF-16 (the names here are BMP characters).
            for (const char16_t c : child.name) {
                const u32 v = c;
                if (v < 0x80) {
                    child_name += static_cast<char>(v);
                } else if (v < 0x800) {
                    child_name += static_cast<char>(0xC0 | (v >> 6));
                    child_name += static_cast<char>(0x80 | (v & 0x3F));
                } else {
                    child_name += static_cast<char>(0xE0 | (v >> 12));
                    child_name += static_cast<char>(0x80 | ((v >> 6) & 0x3F));
                    child_name += static_cast<char>(0x80 | (v & 0x3F));
                }
            }
            if (auto r = remove(base + "/" + child_name); !r.ok()) {
                return r;
            }
        }
    }
    erase_entry(f);
    if (f.cluster != 0) {
        release(f.cluster);
    }
    return {};
}

/// Writes the new entries first, then deletes the old ones; a folder keeps its ".." link.
Result<void> FatImage::rename(std::string_view path, std::string_view new_name) {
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
    std::memcpy(keep.data(), bytes_.data() + f.slots.back(), kEntry);
    std::vector<u8> first_bytes;
    for (const u64 at : f.slots) {
        first_bytes.push_back(bytes_[static_cast<usize>(at)]);
    }
    erase_entry(f);
    if (auto w = write_entry(folder, new_name, f.attributes, f.cluster, f.size, {}); !w.ok()) {
        // Put the old entries back.
        for (usize i = 0; i < f.slots.size(); ++i) {
            bytes_[static_cast<usize>(f.slots[i])] = first_bytes[i];
        }
        return w;
    }
    // Keep the dates of the old entry.
    auto now = lookup(folder, new_name);
    if (now.ok()) {
        u8* e = bytes_.data() + now.value().slots.back();
        std::memcpy(e + 13, keep.data() + 13, 13);
    }
    return {};
}

/// Writes the label field of the boot sector and the volume entry of the root folder.
Result<void> FatImage::set_label(std::string_view label) {
    const auto field = label_field(label.empty() ? std::string_view("NO NAME") : label);
    if (bytes_[38] == 0x29) {
        std::memcpy(bytes_.data() + 43, field.data(), 11);
    }
    auto slots = folder_slots(0);
    if (!slots.ok()) {
        return slots.error();
    }
    for (const u64 at : slots.value()) {
        u8* e = bytes_.data() + at;
        if (e[0] == 0x00) {
            break;
        }
        if (e[0] != kDeleted && e[11] != kLongName && (e[11] & kVolume) != 0) {
            if (label.empty()) {
                e[0] = kDeleted;
            } else {
                std::memcpy(e, field.data(), 11);
            }
            return {};
        }
    }
    if (label.empty()) {
        return {};
    }
    for (const u64 at : slots.value()) {
        u8* e = bytes_.data() + at;
        if (e[0] == 0x00 || e[0] == kDeleted) {
            std::memset(e, 0, kEntry);
            std::memcpy(e, field.data(), 11);
            e[11] = kVolume;
            return {};
        }
    }
    return fail(ErrorCode::io, "The root folder is full");
}

/// Copies the jump and the code around the BPB.
Result<void> FatImage::set_boot_sector(std::span<const u8> sector) {
    if (sector.size() != 512 || sector[510] != 0x55 || sector[511] != 0xAA) {
        return fail(ErrorCode::invalid_argument, "A boot sector has 512 bytes and ends with 55h AAh");
    }
    std::copy_n(sector.begin(), 3, bytes_.begin());
    std::copy(sector.begin() + 62, sector.end(), bytes_.begin() + 62);
    return {};
}

}  // namespace dc::fs
