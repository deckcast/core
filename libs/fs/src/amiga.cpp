// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/amiga.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>

namespace dc::fs {
namespace {

/// The longs of a block.
constexpr u32 kLongs = kAmigaBlockBytes / 4;
/// The entries of the hash table of a header block of 512 bytes.
constexpr u32 kHashSize = kLongs - 56;
/// The block type of a header block (T_HEADER).
constexpr u32 kTypeHeader = 2;
/// The block type of an OFS data block (T_DATA).
constexpr u32 kTypeData = 8;
/// The block type of a file extension block (T_LIST).
constexpr u32 kTypeList = 16;
/// The secondary type of the root.
constexpr s32 kRoot = 1;
/// The secondary type of a folder.
constexpr s32 kUserDir = 2;
/// The secondary type of a soft link.
constexpr s32 kSoftLink = 3;
/// The secondary type of a hard link to a folder.
constexpr s32 kLinkDir = 4;
/// The secondary type of a file.
constexpr s32 kFile = -3;
/// The secondary type of a hard link to a file.
constexpr s32 kLinkFile = -4;
/// The bytes of the data of an OFS data block.
constexpr u32 kOfsData = kAmigaBlockBytes - 24;
/// The deepest folder that the reader follows.
constexpr u32 kMaxDepth = 64;

/// Reads a big-endian long of a block by its long index.
u32 get(std::span<const u8> b, u32 index) noexcept {
    const u8* p = b.data() + usize{index} * 4;
    return (u32{p[0]} << 24U) | (u32{p[1]} << 16U) | (u32{p[2]} << 8U) | u32{p[3]};
}

/// Writes a big-endian long of a block by its long index.
void put(std::span<u8> b, u32 index, u32 value) noexcept {
    u8* p = b.data() + usize{index} * 4;
    p[0] = static_cast<u8>(value >> 24U);
    p[1] = static_cast<u8>(value >> 16U);
    p[2] = static_cast<u8>(value >> 8U);
    p[3] = static_cast<u8>(value);
}

/// Gives the long index of a field from its byte offset from the end of the block, as the descriptions give them.
constexpr u32 from_end(u32 bytes) noexcept {
    return kLongs - bytes / 4;
}

/// The long of the secondary type.
constexpr u32 kSecType = from_end(4);
/// The long of the parent block.
constexpr u32 kParent = from_end(12);
/// The long of the extension block (file extension or directory cache).
constexpr u32 kExtension = from_end(8);
/// The long of the next entry in the same hash chain.
constexpr u32 kHashChain = from_end(16);
/// The byte of the name length.
constexpr u32 kNameByte = kAmigaBlockBytes - 80;
/// The long of the date (days, minutes, ticks).
constexpr u32 kDate = from_end(92);
/// The long of the protection bits.
constexpr u32 kProtect = from_end(192);
/// The long of the byte size of a file.
constexpr u32 kByteSize = from_end(188);
/// The byte of the comment length.
constexpr u32 kCommentByte = kAmigaBlockBytes - 184;
/// The long of the real entry of a hard link.
constexpr u32 kRealEntry = from_end(44);
/// The long of the bitmap flag of the root.
constexpr u32 kBitmapFlag = from_end(200);
/// The long of the first bitmap block of the root.
constexpr u32 kBitmapPages = from_end(196);
/// The bitmap blocks in the root.
constexpr u32 kBitmapPageCount = 25;
/// The long of the extension of the bitmap block list of the root.
constexpr u32 kBitmapExtension = from_end(96);
/// The long of the creation date of the root.
constexpr u32 kCreated = from_end(28);
/// The long of the last change of the volume in the root.
constexpr u32 kVolumeChanged = from_end(40);

/// Gives the checksum of a header or data block: the value that makes the sum of all longs 0, with the checksum
/// long (5) left out.
u32 block_checksum(std::span<const u8> b) noexcept {
    u32 sum = 0;
    for (u32 i = 0; i < kLongs; ++i) {
        if (i != 5) {
            sum += get(b, i);
        }
    }
    return static_cast<u32>(0U - sum);
}

/// Gives the checksum of the boot block (1024 bytes): the sum with carry of all longs except long 1, inverted.
u32 boot_checksum(std::span<const u8> b) noexcept {
    u32 sum = 0;
    for (u32 i = 0; i < kLongs * 2; ++i) {
        if (i == 1) {
            continue;
        }
        const u32 v = get(b, i);
        const u32 before = sum;
        sum += v;
        if (sum < before) {
            ++sum;
        }
    }
    return ~sum;
}

/// Converts text in ISO 8859-1 to UTF-8.
std::string latin1_to_utf8(std::span<const u8> text) {
    std::string out;
    for (const u8 c : text) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else {
            out += static_cast<char>(0xC0 | (c >> 6U));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        }
    }
    return out;
}

/// Converts UTF-8 text to ISO 8859-1. It fails for a character outside ISO 8859-1.
Result<std::vector<u8>> utf8_to_latin1(std::string_view text) {
    std::vector<u8> out;
    for (usize i = 0; i < text.size(); ++i) {
        const auto c = static_cast<u8>(text[i]);
        if (c < 0x80) {
            out.push_back(c);
        } else if ((c == 0xC2 || c == 0xC3) && i + 1 < text.size()) {
            out.push_back(static_cast<u8>(((c & 0x03U) << 6U) | (static_cast<u8>(text[++i]) & 0x3FU)));
        } else {
            return fail(ErrorCode::invalid_argument, "The name has a character that Amiga names cannot have");
        }
    }
    return out;
}

/// Reads the text of a field: a length byte, then the characters (at most max).
std::string field_text(std::span<const u8> b, u32 byte, u32 max) {
    const u32 n = std::min<u32>(b[byte], max);
    return latin1_to_utf8(b.subspan(byte + 1, n));
}

/// Gives the civil date of a day count from 1 January 1978, with the minutes and the ticks.
DateTime amiga_date(u32 days, u32 minutes, u32 ticks) {
    DateTime d;
    if (days > 200000 || minutes >= 1440 || ticks >= 3000) {
        return d;
    }
    // Days from 1970-01-01, then the civil date (the algorithm of Howard Hinnant for the proleptic Gregorian calendar).
    const s64 z = s64{days} + 2922 + 719468;
    const s64 era = z / 146097;
    const auto doe = static_cast<u32>(z - era * 146097);
    const u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const u32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const u32 mp = (5 * doy + 2) / 153;
    const u32 day = doy - (153 * mp + 2) / 5 + 1;
    const u32 month = mp < 10 ? mp + 3 : mp - 9;
    d.year = static_cast<int>(s64{yoe} + era * 400 + (month <= 2 ? 1 : 0));
    d.month = static_cast<int>(month);
    d.day = static_cast<int>(day);
    d.hour = static_cast<int>(minutes / 60);
    d.minute = static_cast<int>(minutes % 60);
    d.second = static_cast<int>(ticks / 50);
    return d;
}

/// Gives the days from 1 January 1978, the minutes and the ticks of a date. A date that is not set gives zeros.
std::array<u32, 3> amiga_stamp(const DateTime& d) {
    if (!d.valid() || d.year < 1978) {
        return {0, 0, 0};
    }
    // Days from 1970-01-01 of the civil date (Howard Hinnant), then from 1978-01-01.
    const s64 y = d.year - (d.month <= 2 ? 1 : 0);
    const s64 era = y / 400;
    const auto yoe = static_cast<u32>(y - era * 400);
    const auto m = static_cast<u32>(d.month);
    const u32 doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + static_cast<u32>(d.day) - 1;
    const u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const s64 days = era * 146097 + doe - 719468 - 2922;
    return {static_cast<u32>(days), static_cast<u32>(d.hour * 60 + d.minute), static_cast<u32>(d.second * 50)};
}

/// Gives the upper case of a name character, with the international table when intl is set.
u8 amiga_upper(u8 c, bool intl) noexcept {
    if (c >= 'a' && c <= 'z') {
        return static_cast<u8>(c - 32);
    }
    if (intl && c >= 0xE0 && c <= 0xFE && c != 0xF7) {
        return static_cast<u8>(c - 32);
    }
    return c;
}

/// Gives the hash of a name (ISO 8859-1): the slot in a hash table of 72 entries.
u32 amiga_hash(std::span<const u8> name, bool intl) noexcept {
    u32 hash = static_cast<u32>(name.size());
    for (const u8 c : name) {
        hash = (hash * 13 + amiga_upper(c, intl)) & 0x7FFU;
    }
    return hash % kHashSize;
}

/// Compares names without case.
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

/// Gives a name in lower case, to sort without case.
std::string fold(std::string_view s) {
    std::string out(s);
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Reads one block of the volume.
Result<void> read_block(BlockSource& source, u32 block, std::span<u8> out) {
    return source.read_bytes(u64{block} * kAmigaBlockBytes, out.first(kAmigaBlockBytes));
}

/// Gives the block count of a source.
u64 source_blocks(BlockSource& source) noexcept {
    return source.block_count() * source.block_size() / kAmigaBlockBytes;
}

/// Reads the boot block and gives the flags byte after "DOS", or fails with parse.
Result<u8> read_dos_type(BlockSource& source, std::span<u8> boot) {
    if (source_blocks(source) < 4) {
        return fail(ErrorCode::parse, "The source is too small for an Amiga volume");
    }
    if (auto r = source.read_bytes(0, boot.first(kAmigaBlockBytes * 2)); !r.ok()) {
        return r.error();
    }
    if (boot[0] != 'D' || boot[1] != 'O' || boot[2] != 'S' || boot[3] > 7) {
        return fail(ErrorCode::parse, "The boot block has no AmigaDOS mark");
    }
    return boot[3];
}

/// Tells if a block is a valid root block: the types, the hash table size and the checksum.
bool root_ok(std::span<const u8> b) noexcept {
    return get(b, 0) == kTypeHeader && static_cast<s32>(get(b, kSecType)) == kRoot && get(b, 3) == kHashSize &&
           get(b, 5) == block_checksum(b);
}

}  // namespace

/// Gives the letters of the protection bits.
std::string amiga_protection_text(u32 protection) {
    std::string out = "hsparwed";
    for (u32 i = 0; i < 8; ++i) {
        const bool bit = ((protection >> (7 - i)) & 1U) != 0;
        // Bits 4 to 7 (h s p a) are set to allow; bits 0 to 3 (r w e d) are set to deny.
        const bool shown = i < 4 ? bit : !bit;
        if (!shown) {
            out[i] = '-';
        }
    }
    return out;
}

/// Checks the boot block and the root block.
bool has_amiga(BlockSource& source) {
    std::array<u8, kAmigaBlockBytes * 2> boot{};
    auto type = read_dos_type(source, boot);
    if (!type.ok() || type.value() > 5) {
        return false;
    }
    std::array<u8, kAmigaBlockBytes> root{};
    const auto blocks = static_cast<u32>(source_blocks(source));
    return read_block(source, blocks / 2, root).ok() && root_ok(root);
}

/// Reads the boot block, the root, the bitmap and all folders.
Result<AmigaVolume> open_amiga(BlockSource& source) {
    std::array<u8, kAmigaBlockBytes * 2> boot{};
    auto type = read_dos_type(source, boot);
    if (!type.ok()) {
        return type.error();
    }
    if (type.value() > 5) {
        return fail(ErrorCode::unsupported, "The long-name Amiga file systems (DOS\\6 and DOS\\7) are not supported");
    }
    const u64 total = source_blocks(source);
    if (total > 0xFFFFFFFFULL) {
        return fail(ErrorCode::parse, "The source is too large for an Amiga volume");
    }
    AmigaVolume v(source);
    auto& info = v.info_;
    info.dos_type = type.value();
    info.ffs = (info.dos_type & 1U) != 0;
    info.international = (info.dos_type & 2U) != 0 || (info.dos_type & 4U) != 0;
    info.dir_cache = (info.dos_type & 4U) != 0;
    info.blocks = static_cast<u32>(total);
    info.bootable = get(boot, 1) == boot_checksum(boot) && get(boot, 3) != 0;
    // The root is in the middle of the disk. The pointer in the boot block is often 880 on any disk, so it is
    // only the second choice.
    std::array<u8, kAmigaBlockBytes> root{};
    u32 root_block = info.blocks / 2;
    if (auto r = read_block(source, root_block, root); !r.ok() || !root_ok(root)) {
        root_block = get(boot, 2);
        if (root_block < 2 || root_block >= info.blocks || !read_block(source, root_block, root).ok() ||
            !root_ok(root)) {
            return fail(ErrorCode::parse, "The Amiga volume has no valid root block");
        }
    }
    info.root_block = root_block;
    info.label = field_text(root, kNameByte, 30);
    info.modified = amiga_date(get(root, kVolumeChanged), get(root, kVolumeChanged + 1), get(root, kVolumeChanged + 2));
    info.created = amiga_date(get(root, kCreated), get(root, kCreated + 1), get(root, kCreated + 2));
    info.bitmap_valid = get(root, kBitmapFlag) == 0xFFFFFFFFU;

    // The bitmap: 25 blocks in the root, then a chain of extension blocks with 127 blocks each.
    std::vector<u32> pages;
    for (u32 i = 0; i < kBitmapPageCount; ++i) {
        if (const u32 p = get(root, kBitmapPages + i); p != 0) {
            pages.push_back(p);
        }
    }
    std::array<u8, kAmigaBlockBytes> block{};
    for (u32 ext = get(root, kBitmapExtension), hops = 0; ext != 0 && ext < info.blocks && hops < 64; ++hops) {
        if (!read_block(source, ext, block).ok()) {
            break;
        }
        for (u32 i = 0; i < kLongs - 1; ++i) {
            if (const u32 p = get(block, i); p != 0) {
                pages.push_back(p);
            }
        }
        ext = get(block, kLongs - 1);
    }
    if (info.bitmap_valid) {
        const u32 bits = info.blocks - 2;
        u32 counted = 0;
        u32 free = 0;
        for (const u32 p : pages) {
            if (p >= info.blocks || !read_block(source, p, block).ok()) {
                break;
            }
            for (u32 i = 1; i < kLongs && counted < bits; ++i) {
                const u32 word = get(block, i);
                for (u32 bit = 0; bit < 32 && counted < bits; ++bit, ++counted) {
                    free += (word >> bit) & 1U;
                }
            }
        }
        info.free_blocks = free;
    }

    v.root_.name = info.label;
    v.root_.folder = true;
    v.root_.modified = amiga_date(get(root, kDate), get(root, kDate + 1), get(root, kDate + 2));
    v.seen_.assign(info.blocks, false);
    v.seen_[root_block] = true;
    if (auto r = v.read_folder(root_block, 0, 0); !r.ok()) {
        return r.error();
    }
    v.seen_.clear();
    return v;
}

/// Follows each hash chain of the table and makes a record for each header.
Result<void> AmigaVolume::read_folder(u32 folder_block, u64 id, u32 depth) {
    if (depth > kMaxDepth) {
        return fail(ErrorCode::parse, "The folders of the Amiga volume are nested too deeply");
    }
    std::array<u8, kAmigaBlockBytes> folder{};
    if (auto r = read_block(*source_, folder_block, folder); !r.ok()) {
        return r.error();
    }
    std::array<u8, kAmigaBlockBytes> h{};
    for (u32 slot = 0; slot < kHashSize; ++slot) {
        for (u32 b = get(folder, 6 + slot); b != 0;) {
            if (b >= info_.blocks || seen_[b]) {
                return fail(ErrorCode::parse, "A hash chain of the Amiga volume points to a bad block");
            }
            seen_[b] = true;
            if (auto r = read_block(*source_, b, h); !r.ok()) {
                return r.error();
            }
            if (get(h, 0) != kTypeHeader) {
                return fail(ErrorCode::parse,
                            "A hash chain of the Amiga volume points to a block that is not a header");
            }
            if (get(h, 5) != block_checksum(h)) {
                ++info_.bad_checksums;
            }
            const auto sec = static_cast<s32>(get(h, kSecType));
            Record rec;
            rec.parent = id;
            rec.file.header = b;
            rec.file.type = sec;
            rec.file.protection = get(h, kProtect);
            rec.file.comment = field_text(h, kCommentByte, 79);
            rec.entry.name = field_text(h, kNameByte, 30);
            rec.entry.modified = amiga_date(get(h, kDate), get(h, kDate + 1), get(h, kDate + 2));
            rec.entry.folder = sec == kUserDir || sec == kLinkDir;
            rec.entry.id = records_.size() + 1;
            std::array<u8, kAmigaBlockBytes> real{};
            std::span<const u8> file_header = h;
            if (sec == kLinkFile) {
                // A hard link to a file: the data comes from the header of the real entry.
                const u32 target = get(h, kRealEntry);
                if (target == 0 || target >= info_.blocks || !read_block(*source_, target, real).ok() ||
                    static_cast<s32>(get(real, kSecType)) != kFile) {
                    return fail(ErrorCode::parse, "A hard link of the Amiga volume points to a bad block");
                }
                file_header = real;
            } else if (sec == kSoftLink) {
                // The target path is a C string after the first 24 bytes.
                const auto text = std::span<const u8>(h).subspan(24, kAmigaBlockBytes - 224);
                const auto end = std::find(text.begin(), text.end(), u8{0});
                rec.entry.link = latin1_to_utf8(text.first(static_cast<usize>(end - text.begin())));
            }
            if (sec == kFile || sec == kLinkFile) {
                const u32 size = get(file_header, kByteSize);
                rec.entry.size = size;
                const u32 data_bytes = info_.ffs ? kAmigaBlockBytes : kOfsData;
                const u32 count = (size + data_bytes - 1) / data_bytes;
                std::vector<u32> data;
                data.reserve(count);
                std::array<u8, kAmigaBlockBytes> list{};
                std::span<const u8> table = file_header;
                for (u32 hops = 0; data.size() < count;) {
                    const u32 high = std::min(get(table, 2), kHashSize);
                    for (u32 i = 0; i < high && data.size() < count; ++i) {
                        data.push_back(get(table, 6 + kHashSize - 1 - i));
                    }
                    if (data.size() >= count) {
                        break;
                    }
                    const u32 next = get(table, kExtension);
                    if (next == 0 || next >= info_.blocks || ++hops > info_.blocks ||
                        !read_block(*source_, next, list).ok() || get(list, 0) != kTypeList) {
                        return fail(ErrorCode::parse, "The file " + rec.entry.name + " has a bad extension block");
                    }
                    table = list;
                }
                u64 left = size;
                for (const u32 d : data) {
                    if (d < 2 || d >= info_.blocks) {
                        return fail(ErrorCode::parse, "The file " + rec.entry.name + " points to a bad data block");
                    }
                    const u64 n = std::min<u64>(left, data_bytes);
                    const u64 at = u64{d} * kAmigaBlockBytes + (info_.ffs ? 0 : 24);
                    if (!rec.entry.extents.empty() &&
                        rec.entry.extents.back().block + rec.entry.extents.back().length == at) {
                        rec.entry.extents.back().length += n;
                    } else {
                        rec.entry.extents.push_back({at, n});
                    }
                    left -= n;
                }
            } else if (sec != kUserDir && sec != kLinkDir && sec != kSoftLink) {
                return fail(ErrorCode::parse, "The Amiga volume has a header of an unknown type");
            }
            const u32 next = get(h, kHashChain);
            records_.push_back(std::move(rec));
            const u64 my_id = records_.size();
            (id == 0 ? root_kids_ : records_[static_cast<usize>(id - 1)].kids).push_back(my_id);
            if (sec == kUserDir) {
                if (auto r = read_folder(b, my_id, depth + 1); !r.ok()) {
                    return r;
                }
            }
            b = next;
        }
    }
    return {};
}

/// Gives the contents of a folder.
const std::vector<u64>& AmigaVolume::kids_of(u64 id) const noexcept {
    return id == 0 ? root_kids_ : records_[static_cast<usize>(id - 1)].kids;
}

/// Gives the entries of the contents of a folder, sorted by name.
Result<std::vector<Entry>> AmigaVolume::list(const Entry& folder) const {
    if (!folder.folder || folder.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of this volume");
    }
    std::vector<Entry> out;
    for (const u64 k : kids_of(folder.id)) {
        out.push_back(records_[static_cast<usize>(k - 1)].entry);
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return fold(a.name) < fold(b.name); });
    return out;
}

/// Walks the path one name at a time from the root.
Result<Entry> AmigaVolume::find(std::string_view path) const {
    const Entry* at = &root_;
    while (!path.empty()) {
        while (!path.empty() && path.front() == '/') {
            path.remove_prefix(1);
        }
        if (path.empty()) {
            break;
        }
        const auto slash = path.find('/');
        const auto name = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash);
        if (!at->folder) {
            return fail(ErrorCode::not_found, "Not a folder: " + at->name);
        }
        const Entry* next = nullptr;
        for (const u64 k : kids_of(at->id)) {
            if (same_name(records_[static_cast<usize>(k - 1)].entry.name, name)) {
                next = &records_[static_cast<usize>(k - 1)].entry;
                break;
            }
        }
        if (next == nullptr) {
            return fail(ErrorCode::not_found, "No such file: " + std::string(name));
        }
        at = next;
    }
    return *at;
}

/// Copies the bytes of the extents.
Result<usize> AmigaVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is a folder");
    }
    if (offset >= file.size) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    u64 done = 0;
    u64 pos = 0;
    for (const auto& e : file.extents) {
        if (done == want) {
            break;
        }
        if (offset + done < pos + e.length) {
            const u64 inside = offset + done - pos;
            const u64 n = std::min(e.length - inside, want - done);
            if (auto r =
                    source_->read_bytes(e.block + inside, out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
                !r.ok()) {
                return r.error();
            }
            done += n;
        }
        pos += e.length;
    }
    return static_cast<usize>(done);
}

/// Gives the facts of the record of the entry.
Result<AmigaFile> AmigaVolume::file_info(const Entry& entry) const {
    if (entry.id == 0 || entry.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
    }
    return records_[static_cast<usize>(entry.id - 1)].file;
}

/// Visits the entries of each folder in name order, depth first.
Result<void> AmigaVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) const {
    /// Visits the contents of one folder. It gives false when visit stopped.
    std::function<bool(u64, const std::string&)> go = [&](u64 id, const std::string& prefix) {
        std::vector<const Record*> kids;
        for (const u64 k : kids_of(id)) {
            kids.push_back(&records_[static_cast<usize>(k - 1)]);
        }
        std::sort(kids.begin(), kids.end(),
                  [](const Record* a, const Record* b) { return fold(a->entry.name) < fold(b->entry.name); });
        for (const auto* r : kids) {
            const std::string path = prefix + "/" + r->entry.name;
            if (!visit(path, r->entry)) {
                return false;
            }
            if (r->file.type == kUserDir && !go(r->entry.id, path)) {
                return false;
            }
        }
        return true;
    };
    go(0, "");
    return {};
}

/// Lays out the boot block, the root, the bitmap and the entries, then writes the bitmap.
Result<std::vector<u8>> make_adf_image(const AdfOptions& options, std::span<const AmigaNewFile> files) {
    const u32 blocks = options.high_density ? 3520 : 1760;
    const u32 root_block = blocks / 2;
    const u32 bitmap_block = root_block + 1;
    const bool intl = options.international;
    std::vector<u8> img(usize{blocks} * kAmigaBlockBytes, 0);
    /// Gives the bytes of a block of the image.
    const auto blk = [&img](u32 b) {
        return std::span<u8>(img).subspan(usize{b} * kAmigaBlockBytes, kAmigaBlockBytes);
    };
    std::vector<bool> used(blocks, false);
    used[0] = used[1] = used[root_block] = used[bitmap_block] = true;
    u32 cursor = bitmap_block + 1;
    /// Gives the next free block: first after the root, then from block 2.
    const auto allocate = [&]() -> Result<u32> {
        for (u32 tries = 0; tries < blocks; ++tries) {
            if (cursor >= blocks) {
                cursor = 2;
            }
            if (!used[cursor]) {
                used[cursor] = true;
                return cursor++;
            }
            ++cursor;
        }
        return fail(ErrorCode::invalid_argument, "The files do not fit on the disk");
    };
    const auto stamp = amiga_stamp(options.date);
    /// Writes a date at a long of a block.
    const auto put_date = [&stamp](std::span<u8> b, u32 at) {
        for (u32 i = 0; i < 3; ++i) {
            put(b, at + i, stamp[i]);
        }
    };
    /// Writes a text field: a length byte and the characters.
    const auto put_text = [](std::span<u8> b, u32 byte, const std::vector<u8>& text) {
        b[byte] = static_cast<u8>(text.size());
        std::copy(text.begin(), text.end(), b.begin() + static_cast<std::ptrdiff_t>(byte + 1));
    };

    // The boot block.
    img[0] = 'D';
    img[1] = 'O';
    img[2] = 'S';
    img[3] = static_cast<u8>((options.ffs ? 1U : 0U) | (intl ? 2U : 0U));
    put(img, 2, root_block);
    // The root.
    auto label = utf8_to_latin1(options.label);
    if (!label.ok() || label.value().empty() || label.value().size() > 30) {
        return fail(ErrorCode::invalid_argument, "The volume name must have 1 to 30 characters");
    }
    {
        auto r = blk(root_block);
        put(r, 0, kTypeHeader);
        put(r, 3, kHashSize);
        put(r, kBitmapFlag, 0xFFFFFFFFU);
        put(r, kBitmapPages, bitmap_block);
        put_date(r, kDate);
        put_date(r, kVolumeChanged);
        put_date(r, kCreated);
        put_text(r, kNameByte, label.value());
        put(r, kSecType, static_cast<u32>(kRoot));
    }

    std::map<std::string, u32> folders;  // The header block of each folder, by its path in lower case.
    folders[""] = root_block;
    std::vector<u32> headers;  // The blocks whose checksum is set at the end.
    headers.push_back(root_block);
    for (const auto& f : files) {
        std::string path = f.path;
        while (!path.empty() && path.front() == '/') {
            path.erase(path.begin());
        }
        const auto slash = path.rfind('/');
        const std::string parent_path = slash == std::string::npos ? "" : path.substr(0, slash);
        const std::string name_text = slash == std::string::npos ? path : path.substr(slash + 1);
        auto name = utf8_to_latin1(name_text);
        if (!name.ok() || name.value().empty() || name.value().size() > 30 ||
            std::find_if(name.value().begin(), name.value().end(),
                         [](u8 c) { return c == ':' || c == '/' || c < 0x20; }) != name.value().end()) {
            return fail(ErrorCode::invalid_argument, "Bad Amiga name: " + f.path);
        }
        auto comment = utf8_to_latin1(f.comment);
        if (!comment.ok() || comment.value().size() > 79) {
            return fail(ErrorCode::invalid_argument, "The comment of " + f.path + " is too long");
        }
        const auto parent = folders.find(fold(parent_path));
        if (parent == folders.end()) {
            return fail(ErrorCode::invalid_argument, "The folder of " + f.path + " is not in the list before it");
        }
        auto header = allocate();
        if (!header.ok()) {
            return header.error();
        }
        const u32 hb = header.value();
        auto h = blk(hb);
        put(h, 0, kTypeHeader);
        put(h, 1, hb);
        put_date(h, kDate);
        put_text(h, kNameByte, name.value());
        put_text(h, kCommentByte, comment.value());
        put(h, kParent, parent->second);
        put(h, kSecType, static_cast<u32>(f.folder ? kUserDir : kFile));
        headers.push_back(hb);
        // Put the header at the end of the hash chain of its slot in the parent folder.
        auto p = blk(parent->second);
        const u32 slot = 6 + amiga_hash(name.value(), intl);
        if (get(p, slot) == 0) {
            put(p, slot, hb);
        } else {
            u32 last = get(p, slot);
            while (get(blk(last), kHashChain) != 0) {
                last = get(blk(last), kHashChain);
            }
            put(blk(last), kHashChain, hb);
        }
        if (f.folder) {
            folders[fold(path)] = hb;
            continue;
        }
        put(h, kByteSize, static_cast<u32>(f.data.size()));
        const u32 data_bytes = options.ffs ? kAmigaBlockBytes : kOfsData;
        const auto count = static_cast<u32>((f.data.size() + data_bytes - 1) / data_bytes);
        std::vector<u32> data;
        for (u32 i = 0; i < count; ++i) {
            auto d = allocate();
            if (!d.ok()) {
                return d.error();
            }
            data.push_back(d.value());
        }
        // The tables: the header, then extension blocks of 72 entries each.
        u32 table_block = hb;
        for (u32 i = 0; i < count; i += kHashSize) {
            if (i > 0) {
                auto ext = allocate();
                if (!ext.ok()) {
                    return ext.error();
                }
                auto e = blk(ext.value());
                put(e, 0, kTypeList);
                put(e, 1, ext.value());
                put(e, kParent, hb);
                put(e, kSecType, static_cast<u32>(kFile));
                put(blk(table_block), kExtension, ext.value());
                headers.push_back(ext.value());
                table_block = ext.value();
            }
            auto t = blk(table_block);
            const u32 n = std::min(kHashSize, count - i);
            put(t, 2, n);
            for (u32 j = 0; j < n; ++j) {
                put(t, 6 + kHashSize - 1 - j, data[i + j]);
            }
        }
        if (count > 0) {
            put(h, 4, data[0]);
        }
        for (u32 i = 0; i < count; ++i) {
            auto d = blk(data[i]);
            const usize at = usize{i} * data_bytes;
            const usize n = std::min<usize>(data_bytes, f.data.size() - at);
            if (options.ffs) {
                std::copy_n(f.data.begin() + static_cast<std::ptrdiff_t>(at), n, d.begin());
            } else {
                put(d, 0, kTypeData);
                put(d, 1, hb);
                put(d, 2, i + 1);
                put(d, 3, static_cast<u32>(n));
                put(d, 4, i + 1 < count ? data[i + 1] : 0);
                std::copy_n(f.data.begin() + static_cast<std::ptrdiff_t>(at), n, d.begin() + 24);
                put(d, 5, block_checksum(d));
            }
        }
    }
    for (const u32 b : headers) {
        put(blk(b), 5, block_checksum(blk(b)));
    }
    // The bitmap: a set bit is a free block, from block 2; long 0 is the checksum.
    auto bm = blk(bitmap_block);
    for (u32 b = 2; b < blocks; ++b) {
        if (!used[b]) {
            const u32 i = b - 2;
            put(bm, 1 + i / 32, get(bm, 1 + i / 32) | (1U << (i % 32)));
        }
    }
    u32 sum = 0;
    for (u32 i = 1; i < kLongs; ++i) {
        sum += get(bm, i);
    }
    put(bm, 0, static_cast<u32>(0U - sum));
    return img;
}

}  // namespace dc::fs
