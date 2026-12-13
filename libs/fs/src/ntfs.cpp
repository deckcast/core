// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The NTFS writer, from public documentation of the NTFS 3.1 on-disk format: the boot sector (BPB), the FILE
// records with their update sequence array, the resident and non-resident attributes with run lists, the
// $I30 file name indexes (INDEX_ROOT, INDEX_ALLOCATION with INDX blocks, and BITMAP), and the system files
// $MFT, $MFTMirr, $LogFile, $Volume, $AttrDef, the root folder, $Bitmap, $Boot, $BadClus, $Secure, $UpCase and
// $Extend with $Quota, $ObjId and $Reparse.

#include <deckcast/fs/ntfs.hpp>

#include "ntfs_upcase.hpp"
#include "udf_descriptors.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The bytes of an INDX block.
constexpr u32 kIndexBlock = 4096;
/// The bytes of the update sequence stride.
constexpr usize kStride = 512;
/// The bytes of $Boot.
constexpr u64 kBootBytes = 8192;
/// The smallest volume.
constexpr u64 kMinBytes = u64{8} << 20;
/// The bytes of a part of a file for one write.
constexpr usize kPart = usize{4} << 20;
/// The first MFT record of a file of the user.
constexpr u64 kFirstUserRecord = 27;
/// The security id of all files.
constexpr u32 kSecurityId = 0x100;
/// The bytes of the second copy of $SDS: each descriptor is also at offset + 256 KiB.
constexpr u64 kSdsMirror = 0x40000;

/// The attribute types.
enum : u32 {
    kStandardInformation = 0x10,
    kFileName = 0x30,
    kVolumeName = 0x60,
    kVolumeInformation = 0x70,
    kData = 0x80,
    kIndexRoot = 0x90,
    kIndexAllocation = 0xA0,
    kBitmap = 0xB0,
    kEnd = 0xFFFFFFFF,
};

/// The MFT records of the system files.
enum : u64 {
    kMft = 0,
    kMftMirr = 1,
    kLogFile = 2,
    kVolume = 3,
    kAttrDef = 4,
    kRoot = 5,
    kBitmapFile = 6,
    kBoot = 7,
    kBadClus = 8,
    kSecure = 9,
    kUpCase = 10,
    kExtend = 11,
    kQuota = 24,
    kObjId = 25,
    kReparse = 26,
};

/// The file attribute flags.
constexpr u32 kHidden = 0x02;
constexpr u32 kSystem = 0x04;
constexpr u32 kArchive = 0x20;
constexpr u32 kDirectoryFlag = 0x10000000;
constexpr u32 kViewIndexFlag = 0x20000000;

/// The record flags.
constexpr u16 kInUse = 0x01;
constexpr u16 kDirectoryRecord = 0x02;
constexpr u16 kExtensionRecord = 0x04;  ///< A file in $Extend.
constexpr u16 kViewIndexRecord = 0x08;

/// The collation rules.
constexpr u32 kCollateFileName = 0x01;
constexpr u32 kCollateUlong = 0x10;
constexpr u32 kCollateSid = 0x11;
constexpr u32 kCollateSecurityHash = 0x12;
constexpr u32 kCollateUlongs = 0x13;

/// Puts a 16-bit little-endian value.
void put16(u8* p, u64 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Puts a 32-bit little-endian value.
void put32(u8* p, u64 v) noexcept {
    for (usize i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8U * i));
    }
}

/// Puts a 64-bit little-endian value.
void put64(u8* p, u64 v) noexcept {
    for (usize i = 0; i < 8; ++i) {
        p[i] = static_cast<u8>(v >> (8U * i));
    }
}

/// Gets a 16-bit little-endian value.
u16 get16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Rounds a value up to a multiple of a step.
constexpr u64 round_up(u64 v, u64 step) noexcept {
    return (v + step - 1) / step * step;
}

/// Rounds a size in memory up to a multiple of 8.
constexpr usize align8(usize v) noexcept {
    return (v + 7) / 8 * 8;
}

/// Gives a byte count of the volume as a size in memory. The values that pass here are small: the system files,
/// a record or a part of a write.
constexpr usize sz(u64 v) noexcept {
    return static_cast<usize>(v);
}

/// Tells if a value is a power of two.
bool power_of_two(u64 v) noexcept {
    return v != 0 && (v & (v - 1)) == 0;
}

/// Gives the base-2 logarithm of a power of two.
u32 log2(u64 v) noexcept {
    u32 n = 0;
    while (v > 1) {
        v >>= 1U;
        ++n;
    }
    return n;
}

/// Gives a file reference: the record number in the low 48 bits and the sequence number in the high 16 bits.
constexpr u64 reference(u64 record, u16 sequence) noexcept {
    return record | (u64{sequence} << 48U);
}

/// Gives the sequence number of a record: the record number for the system files ($MFT has 1), else 1.
constexpr u16 sequence_of(u64 record) noexcept {
    return record == 0 ? 1 : (record < 16 ? static_cast<u16>(record) : 1);
}

/// Gives the days from 1970-01-01 to a date of the Gregorian calendar.
s64 days_from_civil(s64 y, s64 m, s64 d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const s64 era = (y >= 0 ? y : y - 399) / 400;
    const s64 yoe = y - era * 400;
    const s64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const s64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/// Gives the NTFS time of a date: the 100 ns intervals from 1601-01-01 UTC. A date that is not set gives the
/// fallback.
u64 nt_time(const DateTime& d, const DateTime& fallback) noexcept {
    const DateTime& t = d.valid() ? d : fallback;
    const s64 days = days_from_civil(t.year, std::clamp(t.month, 1, 12), std::clamp(t.day, 1, 31));
    const s64 seconds = days * 86400 + s64{t.hour} * 3600 + s64{t.minute} * 60 + t.second - s64{t.utc_offset_min} * 60;
    const s64 since_1601 = seconds + 11644473600LL;
    return since_1601 < 0 ? 0 : static_cast<u64>(since_1601) * 10000000ULL;
}

/// Puts the update sequence array in a record or an INDX block: the last two bytes of each 512-byte stride go
/// to the array, and the update sequence number takes their place.
void protect(std::span<u8> block, usize usa_offset) noexcept {
    const u16 usn = 1;
    put16(block.data() + usa_offset, usn);
    const usize strides = block.size() / kStride;
    for (usize i = 1; i <= strides; ++i) {
        u8* end = block.data() + i * kStride - 2;
        put16(block.data() + usa_offset + 2 * i, get16(end));
        put16(end, usn);
    }
}

/// Gives the bytes that a signed value needs in a run list.
usize signed_bytes(s64 v) noexcept {
    usize n = 1;
    while (n < 8) {
        const s64 low = -(s64{1} << (8 * n - 1));
        const s64 high = (s64{1} << (8 * n - 1)) - 1;
        if (v >= low && v <= high) {
            break;
        }
        ++n;
    }
    return n;
}

/// One run of clusters of a non-resident attribute. A run without an LCN is sparse.
struct Run {
    std::optional<u64> lcn;  ///< The first cluster, or none for a sparse run.
    u64 length{0};           ///< The clusters.
};

/// Makes a run list.
std::vector<u8> run_list(const std::vector<Run>& runs) {
    std::vector<u8> out;
    s64 previous = 0;
    for (const auto& run : runs) {
        const auto length = static_cast<s64>(run.length);
        const usize lb = signed_bytes(length);
        usize ob = 0;
        s64 delta = 0;
        if (run.lcn) {
            delta = static_cast<s64>(*run.lcn) - previous;
            ob = signed_bytes(delta);
            previous = static_cast<s64>(*run.lcn);
        }
        out.push_back(static_cast<u8>(lb | (ob << 4U)));
        for (usize i = 0; i < lb; ++i) {
            out.push_back(static_cast<u8>(static_cast<u64>(length) >> (8 * i)));
        }
        for (usize i = 0; i < ob; ++i) {
            out.push_back(static_cast<u8>(static_cast<u64>(delta) >> (8 * i)));
        }
    }
    out.push_back(0);
    return out;
}

/// An MFT file record that is being built.
class Record {
public:
    /// Starts a record with its number, sequence number and flags.
    Record(u32 size, u64 number, u16 flags) : bytes_(size, 0) {
        std::memcpy(bytes_.data(), "FILE", 4);
        put16(&bytes_[0x04], 0x30);
        put16(&bytes_[0x06], 1 + size / kStride);
        put16(&bytes_[0x10], sequence_of(number));
        put16(&bytes_[0x12], flags & kInUse ? 1 : 0);
        used_ = align8(0x30 + 2 * (1 + usize{size} / kStride));
        put16(&bytes_[0x14], used_);
        put16(&bytes_[0x16], flags);
        put32(&bytes_[0x1C], size);
        put32(&bytes_[0x2C], number);
    }

    /// Sets the hard link count: the directory entries that point to the record.
    void set_links(u16 links) noexcept { put16(&bytes_[0x12], links); }

    /// Gives the free bytes, less the end marker.
    [[nodiscard]] usize free() const noexcept { return bytes_.size() - used_ - 8; }

    /// Adds a resident attribute.
    Result<void> resident(u32 type, std::u16string_view name, std::span<const u8> value, bool indexed = false) {
        const usize value_offset = align8(0x18 + name.size() * 2);
        const usize length = align8(value_offset + value.size());
        u8* a = begin(type, length, false, name, 0x18);
        if (a == nullptr) {
            return fail(ErrorCode::invalid_argument, "An NTFS file record is full");
        }
        put32(a + 0x10, value.size());
        put16(a + 0x14, value_offset);
        a[0x16] = indexed ? 1 : 0;
        std::copy(value.begin(), value.end(), a + value_offset);
        return {};
    }

    /// Adds a non-resident attribute with its runs, data size and initialized size.
    Result<void> non_resident(u32 type, std::u16string_view name, const std::vector<Run>& runs, u64 data_size,
                              u64 initialized, u64 cluster_bytes) {
        const auto list = run_list(runs);
        const usize list_offset = align8(0x40 + name.size() * 2);
        const usize length = align8(list_offset + list.size());
        u8* a = begin(type, length, true, name, 0x40);
        if (a == nullptr) {
            return fail(ErrorCode::invalid_argument, "An NTFS file record is full");
        }
        u64 clusters = 0;
        for (const auto& run : runs) {
            clusters += run.length;
        }
        put64(a + 0x10, 0);
        put64(a + 0x18, clusters - 1);
        put16(a + 0x20, list_offset);
        put64(a + 0x28, clusters * cluster_bytes);
        put64(a + 0x30, data_size);
        put64(a + 0x38, initialized);
        std::copy(list.begin(), list.end(), a + list_offset);
        return {};
    }

    /// Ends the attributes, puts the update sequence array and gives the bytes.
    std::vector<u8> finish() {
        put32(&bytes_[used_], kEnd);
        put32(&bytes_[0x18], used_ + 8);
        put16(&bytes_[0x28], next_id_);
        protect(bytes_, 0x30);
        return std::move(bytes_);
    }

private:
    /// Puts the common header of an attribute and gives it, or nullptr when the record has no space.
    u8* begin(u32 type, usize length, bool non_resident, std::u16string_view name, usize name_offset) {
        if (used_ + length + 8 > bytes_.size()) {
            return nullptr;
        }
        u8* a = &bytes_[used_];
        put32(a, type);
        put32(a + 0x04, length);
        a[0x08] = non_resident ? 1 : 0;
        a[0x09] = static_cast<u8>(name.size());
        put16(a + 0x0A, name.empty() ? (non_resident ? 0x40 : 0x18) : name_offset);
        put16(a + 0x0E, next_id_++);
        for (usize i = 0; i < name.size(); ++i) {
            put16(a + name_offset + 2 * i, name[i]);
        }
        used_ += length;
        return a;
    }

    std::vector<u8> bytes_;  ///< The record.
    usize used_{0};          ///< The bytes in use.
    u16 next_id_{0};         ///< The next attribute id.
};

/// Makes a $STANDARD_INFORMATION value (NTFS 3.x, 72 bytes).
std::vector<u8> standard_information(u64 time, u32 attributes) {
    std::vector<u8> v(0x48, 0);
    for (usize i = 0; i < 4; ++i) {
        put64(&v[i * 8], time);
    }
    put32(&v[0x20], attributes);
    put32(&v[0x34], kSecurityId);
    return v;
}

/// Makes a $FILE_NAME value.
std::vector<u8> file_name(u64 parent, u64 time, u64 allocated, u64 size, u32 flags, std::u16string_view name,
                          u8 space) {
    std::vector<u8> v(0x42 + name.size() * 2, 0);
    put64(&v[0x00], parent);
    for (usize i = 0; i < 4; ++i) {
        put64(&v[0x08 + i * 8], time);
    }
    put64(&v[0x28], allocated);
    put64(&v[0x30], size);
    put32(&v[0x38], flags);
    v[0x40] = static_cast<u8>(name.size());
    v[0x41] = space;
    for (usize i = 0; i < name.size(); ++i) {
        put16(&v[0x42 + i * 2], name[i]);
    }
    return v;
}

/// One entry of an index: the bytes of the entry without the sub-node VCN and the flags, and its child.
struct IndexEntry {
    std::vector<u8> bytes;  ///< The entry header and the key (and the data of a view index), 8-byte aligned.
    s64 child{-1};          ///< The INDX block of the sub-node, or -1.
};

/// Makes a file name index entry for a file reference and a $FILE_NAME value.
IndexEntry name_entry(u64 file, std::span<const u8> key) {
    IndexEntry e;
    e.bytes.assign(align8(0x10 + key.size()), 0);
    put64(&e.bytes[0], file);
    put16(&e.bytes[0x08], e.bytes.size());
    put16(&e.bytes[0x0A], key.size());
    std::copy(key.begin(), key.end(), e.bytes.begin() + 0x10);
    return e;
}

/// Gives the bytes of an entry in a node: the entry, and the VCN of its sub-node.
usize entry_bytes(const IndexEntry& e) noexcept {
    return e.bytes.size() + (e.child >= 0 ? 8 : 0);
}

/// One node of an index: its entries and the child of its end entry.
struct IndexNode {
    std::vector<IndexEntry> entries;  ///< The entries in collation order.
    s64 end_child{-1};                ///< The INDX block of the end entry, or -1.

    /// Gives the bytes of the entries and the end entry.
    [[nodiscard]] usize bytes() const noexcept {
        usize n = 0x10 + (end_child >= 0 ? 8 : 0);
        for (const auto& e : entries) {
            n += entry_bytes(e);
        }
        return n;
    }
};

/// Puts the entries of a node, with the flags and the sub-node VCNs, from a place; gives the bytes put.
usize put_entries(const IndexNode& node, u8* out, u64 vcn_per_block) {
    usize at = 0;
    for (const auto& e : node.entries) {
        std::copy(e.bytes.begin(), e.bytes.end(), out + at);
        const usize length = entry_bytes(e);
        put16(out + at + 0x08, length);
        put16(out + at + 0x0C, e.child >= 0 ? 1 : 0);
        if (e.child >= 0) {
            put64(out + at + length - 8, static_cast<u64>(e.child) * vcn_per_block);
        }
        at += length;
    }
    const usize end = 0x10 + (node.end_child >= 0 ? 8 : 0);
    std::fill(out + at, out + at + end, u8{0});
    put16(out + at + 0x08, end);
    put16(out + at + 0x0C, 2 | (node.end_child >= 0 ? 1 : 0));
    if (node.end_child >= 0) {
        put64(out + at + 0x10, static_cast<u64>(node.end_child) * vcn_per_block);
    }
    return at + end;
}

/// Builds a B+ tree of entries: INDX blocks from the leaves up, until the entries of the top fit in the root.
/// Gives the root node; the blocks get their nodes in the order of their numbers.
IndexNode build_tree(std::vector<IndexEntry> entries, usize root_space, std::vector<IndexNode>& blocks) {
    IndexNode top{std::move(entries), -1};
    const usize block_space = kIndexBlock - 0x40;
    while (top.bytes() > root_space) {
        std::vector<IndexEntry> separators;
        IndexNode node;
        usize used = 0x10 + (top.end_child >= 0 ? 8 : 0);
        for (auto& e : top.entries) {
            if (used + entry_bytes(e) > block_space && node.entries.size() >= 2) {
                IndexEntry separator = std::move(node.entries.back());
                node.entries.pop_back();
                node.end_child = separator.child;
                separator.child = static_cast<s64>(blocks.size());
                blocks.push_back(std::move(node));
                separators.push_back(std::move(separator));
                node = IndexNode{};
                used = 0x10 + (top.end_child >= 0 ? 8 : 0);
            }
            used += entry_bytes(e);
            node.entries.push_back(std::move(e));
        }
        node.end_child = top.end_child;
        const auto last = static_cast<s64>(blocks.size());
        blocks.push_back(std::move(node));
        top = IndexNode{std::move(separators), last};
    }
    return top;
}

/// Makes an INDX block of a node at a VCN.
std::vector<u8> index_block(const IndexNode& node, u64 vcn, u64 vcn_per_block) {
    std::vector<u8> b(kIndexBlock, 0);
    std::memcpy(b.data(), "INDX", 4);
    put16(&b[0x04], 0x28);
    put16(&b[0x06], 1 + kIndexBlock / kStride);
    put64(&b[0x10], vcn);
    const usize entries = 0x40;
    const usize length = put_entries(node, &b[entries], vcn_per_block);
    put32(&b[0x18], entries - 0x18);
    put32(&b[0x1C], entries - 0x18 + length);
    put32(&b[0x20], kIndexBlock - 0x18);
    bool children = node.end_child >= 0;
    b[0x24] = children ? 1 : 0;
    protect(b, 0x28);
    return b;
}

/// Makes an $INDEX_ROOT value with a node.
std::vector<u8> index_root(u32 indexed_type, u32 collation, const IndexNode& node, bool large, u64 vcn_per_block,
                           u32 cluster_bytes) {
    std::vector<u8> v(0x20 + node.bytes(), 0);
    put32(&v[0x00], indexed_type);
    put32(&v[0x04], collation);
    put32(&v[0x08], kIndexBlock);
    v[0x0C] = static_cast<u8>(kIndexBlock / cluster_bytes);
    const usize length = put_entries(node, &v[0x20], vcn_per_block);
    put32(&v[0x10], 0x10);
    put32(&v[0x14], 0x10 + length);
    put32(&v[0x18], 0x10 + length);
    v[0x1C] = large ? 1 : 0;
    return v;
}

/// Gives the upper case of a name with the table.
std::u16string upcase(std::u16string_view name) {
    const auto& table = ntfs_upcase_table();
    std::u16string out(name);
    for (auto& c : out) {
        c = static_cast<char16_t>(table[static_cast<u16>(c)]);
    }
    return out;
}

/// Tells if a name has a character that Windows does not allow in a file name.
bool bad_name(std::u16string_view name) noexcept {
    if (name.empty() || name == u"." || name == u"..") {
        return true;
    }
    for (const char16_t c : name) {
        if (c < 0x20 || c == u'"' || c == u'*' || c == u'/' || c == u':' || c == u'<' || c == u'>' || c == u'?' ||
            c == u'\\' || c == u'|') {
            return true;
        }
    }
    return false;
}

/// Tells if a name is a valid upper case 8.3 name, which the Win32 and DOS name space can keep in one name.
bool dos_name(std::u16string_view name) noexcept {
    const auto dot = name.find(u'.');
    const auto base = name.substr(0, dot);
    const auto ext = dot == std::u16string_view::npos ? std::u16string_view{} : name.substr(dot + 1);
    if (base.empty() || base.size() > 8 || ext.size() > 3 || ext.find(u'.') != std::u16string_view::npos ||
        (dot != std::u16string_view::npos && ext.empty())) {
        return false;
    }
    for (const char16_t c : name) {
        const bool letter = c >= u'A' && c <= u'Z';
        const bool digit = c >= u'0' && c <= u'9';
        if (!letter && !digit && c != u'.' &&
            std::u16string_view(u"$%'-_@~`!(){}^#&").find(c) == std::u16string_view::npos) {
            return false;
        }
    }
    return true;
}

/// One file or folder of the volume.
struct Item {
    std::u16string name;          ///< The name.
    std::u16string key;           ///< The name in upper case, to compare names.
    bool folder{false};           ///< True for a folder.
    u64 size{0};                  ///< The bytes of a file.
    DateTime modified;            ///< The date.
    s64 node{-1};                 ///< The index of the node, or -1 for a folder that a path made.
    usize parent{0};              ///< The parent item.
    std::vector<usize> children;  ///< The items in the folder.
    u64 record{0};                ///< The MFT record.
    u64 lcn{0};                   ///< The first cluster of a non-resident file.
    u64 clusters{0};              ///< The clusters of a non-resident file.
    bool resident{false};         ///< The data is in the record.
    std::vector<u8> name_value;   ///< The $FILE_NAME value.
    std::u16string dos;           ///< The DOS (8.3) name of a name that is not a valid 8.3 name, or empty.
    std::vector<u8> dos_value;    ///< The $FILE_NAME value of the DOS name, or empty.
};

/// Builds the tree of the nodes. Item 0 is the root folder.
Result<std::vector<Item>> build_items(const std::vector<FatNode>& nodes) {
    std::vector<Item> items(1);
    items[0].folder = true;
    items[0].record = kRoot;
    std::vector<std::map<std::u16string, usize>> names(1);
    for (usize n = 0; n < nodes.size(); ++n) {
        const auto& node = nodes[n];
        usize parent = 0;
        std::string_view rest = node.path;
        for (;;) {
            const auto slash = rest.find('/');
            const std::u16string name = udf::utf8_to_utf16(rest.substr(0, slash));
            const bool last = slash == std::string_view::npos;
            if (bad_name(name) || name.size() > 255) {
                return fail(ErrorCode::invalid_argument,
                            "The path \"" + node.path + "\" has a name that NTFS cannot keep");
            }
            std::u16string key = upcase(name);
            if (parent == 0 && !key.empty() && key[0] == u'$') {
                return fail(ErrorCode::invalid_argument,
                            "The path \"" + node.path + "\" starts with '$', which the system files use");
            }
            const auto found = names[parent].find(key);
            if (found != names[parent].end()) {
                Item& old = items[found->second];
                if (!last) {
                    if (!old.folder) {
                        return fail(ErrorCode::invalid_argument, "The path \"" + node.path + "\" goes through a file");
                    }
                    parent = found->second;
                    rest = rest.substr(slash + 1);
                    continue;
                }
                if (!node.folder || !old.folder || old.node >= 0) {
                    return fail(ErrorCode::invalid_argument, "Two entries have the name \"" + node.path + "\"");
                }
                old.node = static_cast<s64>(n);
                old.modified = node.modified;
                break;
            }
            Item item;
            item.name = name;
            item.key = std::move(key);
            item.folder = !last || node.folder;
            item.parent = parent;
            if (last) {
                item.node = static_cast<s64>(n);
                item.size = node.folder ? 0 : node.size;
                item.modified = node.modified;
            }
            const usize index = items.size();
            names[parent].emplace(item.key, index);
            items.push_back(std::move(item));
            names.emplace_back();
            items[parent].children.push_back(index);
            if (last) {
                break;
            }
            parent = index;
            rest = rest.substr(slash + 1);
        }
    }
    return items;
}

/// Makes a self-relative security descriptor: the owner and the group are the Administrators group, and the
/// DACL lets Everyone and SYSTEM do all, with inheritance to the files and folders in a folder.
std::vector<u8> security_descriptor() {
    const std::array<u8, 16> admins{1, 2, 0, 0, 0, 0, 0, 5, 0x20, 0, 0, 0, 0x20, 2, 0, 0};
    const std::array<u8, 12> everyone{1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
    const std::array<u8, 12> system{1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
    std::vector<u8> sd(0x14, 0);
    sd[0] = 1;
    put16(&sd[2], 0x8004);
    // The DACL: the header and two ACCESS_ALLOWED ACEs.
    const usize dacl = sd.size();
    std::vector<u8> acl(8, 0);
    for (const auto& sid : {std::span<const u8>(everyone), std::span<const u8>(system)}) {
        std::vector<u8> ace(8 + sid.size(), 0);
        ace[0] = 0;
        ace[1] = 0x03;
        put16(&ace[2], ace.size());
        put32(&ace[4], 0x001F01FF);
        std::copy(sid.begin(), sid.end(), ace.begin() + 8);
        acl.insert(acl.end(), ace.begin(), ace.end());
    }
    acl[0] = 2;
    put16(&acl[2], acl.size());
    put16(&acl[4], 2);
    sd.insert(sd.end(), acl.begin(), acl.end());
    const usize owner = sd.size();
    sd.insert(sd.end(), admins.begin(), admins.end());
    const usize group = sd.size();
    sd.insert(sd.end(), admins.begin(), admins.end());
    put32(&sd[4], owner);
    put32(&sd[8], group);
    put32(&sd[0x10], dacl);
    return sd;
}

/// Makes the $AttrDef table: 15 attribute definitions and an empty one, 160 bytes each.
std::vector<u8> attribute_definitions() {
    struct Def {
        std::u16string_view name;
        u32 type;
        u32 collation;
        u32 flags;
        u64 min;
        u64 max;
    };
    constexpr u64 kAny = ~u64{0};
    const std::array<Def, 15> defs{{
        {u"$STANDARD_INFORMATION", 0x10, 0, 0x40, 0x30, 0x48},
        {u"$ATTRIBUTE_LIST", 0x20, 0, 0x80, 0, kAny},
        {u"$FILE_NAME", 0x30, 0, 0x42, 0x44, 0x242},
        {u"$OBJECT_ID", 0x40, 0, 0x40, 0, 0x100},
        {u"$SECURITY_DESCRIPTOR", 0x50, 0, 0x80, 0, kAny},
        {u"$VOLUME_NAME", 0x60, 0, 0x40, 2, 0x100},
        {u"$VOLUME_INFORMATION", 0x70, 0, 0x40, 0x0C, 0x0C},
        {u"$DATA", 0x80, 0, 0x00, 0, kAny},
        {u"$INDEX_ROOT", 0x90, 0, 0x40, 0, kAny},
        {u"$INDEX_ALLOCATION", 0xA0, 0, 0x80, 0, kAny},
        {u"$BITMAP", 0xB0, 0, 0x80, 0, kAny},
        {u"$REPARSE_POINT", 0xC0, 0, 0x80, 0, 0x4000},
        {u"$EA_INFORMATION", 0xD0, 0, 0x40, 8, 8},
        {u"$EA", 0xE0, 0, 0x00, 0, 0x10000},
        {u"$LOGGED_UTILITY_STREAM", 0x100, 0, 0x80, 0, 0x10000},
    }};
    std::vector<u8> table(16 * 160, 0);
    for (usize i = 0; i < defs.size(); ++i) {
        u8* d = &table[i * 160];
        for (usize c = 0; c < defs[i].name.size(); ++c) {
            put16(d + c * 2, defs[i].name[c]);
        }
        put32(d + 0x80, defs[i].type);
        put32(d + 0x88, defs[i].collation);
        put32(d + 0x8C, defs[i].flags);
        put64(d + 0x90, defs[i].min);
        put64(d + 0x98, defs[i].max);
    }
    return table;
}

/// Makes the boot sector.
std::vector<u8> boot_sector(const NtfsLayout& l, const NtfsOptions& options) {
    std::vector<u8> b(l.sector_size, 0);
    b[0] = 0xEB;
    b[1] = 0x52;
    b[2] = 0x90;
    std::memcpy(&b[3], "NTFS    ", 8);
    put16(&b[0x0B], l.sector_size);
    b[0x0D] = static_cast<u8>(l.cluster_bytes / l.sector_size);
    b[0x15] = 0xF8;
    put16(&b[0x18], 63);
    put16(&b[0x1A], 255);
    put32(&b[0x1C], options.hidden_sectors);
    put32(&b[0x24], 0x00800080);
    put64(&b[0x28], l.sectors - 1);
    put64(&b[0x30], l.mft_lcn);
    put64(&b[0x38], l.mirror_lcn);
    b[0x40] = l.record_bytes >= l.cluster_bytes ? static_cast<u8>(l.record_bytes / l.cluster_bytes)
                                                : static_cast<u8>(-static_cast<s32>(log2(l.record_bytes)));
    b[0x44] = static_cast<u8>(kIndexBlock / l.cluster_bytes);
    put64(&b[0x48], options.serial);
    const auto code = options.boot_code.empty() ? no_bios_boot_code() : options.boot_code;
    std::copy(code.begin(), code.end(), b.begin() + 0x54);
    b[510] = 0x55;
    b[511] = 0xAA;
    return b;
}

/// Tells if the cancel flag is set.
bool stopped(const std::atomic<bool>* cancel) noexcept {
    return cancel != nullptr && cancel->load();
}

/// Gives a view index entry (for $SII and $SDH): the key and the data after it.
IndexEntry view_entry(std::span<const u8> key, std::span<const u8> data, usize length) {
    IndexEntry e;
    e.bytes.assign(length, 0);
    put16(&e.bytes[0x00], 0x10 + key.size());
    put16(&e.bytes[0x02], data.size());
    put16(&e.bytes[0x08], length);
    put16(&e.bytes[0x0A], key.size());
    std::copy(key.begin(), key.end(), e.bytes.begin() + 0x10);
    std::copy(data.begin(), data.end(), e.bytes.begin() + 0x10 + static_cast<std::ptrdiff_t>(key.size()));
    return e;
}

/// A folder index: the root node and the INDX blocks.
struct FolderIndex {
    IndexNode root;                 ///< The entries in the record.
    std::vector<IndexNode> blocks;  ///< The INDX blocks.
    u64 lcn{0};                     ///< The first cluster of the blocks.
};

}  // namespace

/// Fills the table with the identity, then applies each run.
const std::vector<u16>& ntfs_upcase_table() {
    static const std::vector<u16> table = [] {
        std::vector<u16> t(65536);
        for (usize i = 0; i < t.size(); ++i) {
            t[i] = static_cast<u16>(i);
        }
        for (const auto& run : ntfs_detail::kUpcaseRuns) {
            for (u32 i = 0; i < run.count; ++i) {
                const u32 c = run.first + i * run.step;
                t[c] = static_cast<u16>(static_cast<s32>(c) + run.delta);
            }
        }
        return t;
    }();
    return table;
}

/// Rotates the hash left by 3 bits and adds each word.
u32 ntfs_security_hash(std::span<const u8> descriptor) noexcept {
    u32 hash = 0;
    for (usize i = 0; i + 4 <= descriptor.size(); i += 4) {
        const u32 word = u32{descriptor[i]} | (u32{descriptor[i + 1]} << 8U) | (u32{descriptor[i + 2]} << 16U) |
                         (u32{descriptor[i + 3]} << 24U);
        hash = ((hash << 3U) | (hash >> 29U)) + word;
    }
    return hash;
}

/// Plans the clusters, builds the records and the indexes, and writes the volume.
Result<NtfsReport> write_ntfs(RawDrive& drive, u64 offset, u64 bytes, const std::vector<FatNode>& nodes,
                              const NtfsOptions& options, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) {
    const u32 ss = drive.sector_size();
    if (offset % ss != 0 || bytes % ss != 0 || offset + bytes > drive.size()) {
        return fail(ErrorCode::invalid_argument, "The NTFS volume does not fit on the drive at whole sectors");
    }
    if (bytes < kMinBytes) {
        return fail(ErrorCode::invalid_argument, "An NTFS volume needs at least 8 MiB");
    }
    const u32 cb = options.cluster_bytes == 0 ? std::max<u32>(4096, ss) : options.cluster_bytes;
    if (!power_of_two(cb) || cb < ss || cb > kIndexBlock || !power_of_two(ss) || ss < 512 || ss > 4096) {
        return fail(ErrorCode::invalid_argument,
                    "The NTFS cluster size must be a power of two from the sector size "
                    "to 4096 bytes");
    }
    const auto label = udf::utf8_to_utf16(options.label);
    if (label.size() > 32) {
        return fail(ErrorCode::invalid_argument, "An NTFS volume label has at most 32 characters");
    }
    NtfsReport report;
    NtfsLayout& l = report.layout;
    l.sector_size = ss;
    l.sectors = bytes / ss;
    l.cluster_bytes = cb;
    l.clusters = (l.sectors - 1) * ss / cb;
    l.record_bytes = std::max<u32>(1024, ss);
    const u32 rb = l.record_bytes;
    const u64 vcn_per_block = kIndexBlock / cb;
    const DateTime fallback{2000, 1, 1, 0, 0, 0, 0};
    const u64 now = nt_time(options.formatted, fallback);

    auto built = build_items(nodes);
    if (!built.ok()) {
        return built.error();
    }
    auto items = std::move(built).value();

    // The MFT records: the system files, then the folders and the files in tree order.
    u64 next_record = kFirstUserRecord;
    for (usize i = 1; i < items.size(); ++i) {
        items[i].record = next_record++;
    }
    l.mft_records = round_up(std::max<u64>(next_record + 8, 64), std::max<u64>(1, cb / rb));
    const u64 mft_bytes = l.mft_records * rb;
    const u64 mft_bitmap_bytes = round_up((l.mft_records + 7) / 8, 8);
    const u64 bitmap_bytes = round_up((l.clusters + 7) / 8, 8);
    const u64 log_bytes = round_up(std::clamp<u64>(bytes / 256, u64{2} << 20, u64{64} << 20), cb);
    const auto attrdef = attribute_definitions();
    const auto sd = security_descriptor();
    const u32 sd_hash = ntfs_security_hash(sd);
    const u64 sds_entry = 0x14 + sd.size();
    const u64 sds_bytes = kSdsMirror + sds_entry;
    const u64 upcase_bytes = 65536 * 2;

    // The clusters: $Boot, $MFT, $MFTMirr, $LogFile, $AttrDef, $Bitmap, $UpCase, $SDS, the MFT bitmap, the
    // folder indexes, then the files.
    u64 next = 0;
    const auto take = [&next, cb](u64 size) {
        const u64 first = next;
        next += std::max<u64>(1, (size + cb - 1) / cb);
        return first;
    };
    const u64 boot_lcn = take(kBootBytes);
    l.mft_lcn = take(mft_bytes);
    l.mirror_lcn = take(4 * u64{rb});
    const u64 log_lcn = take(log_bytes);
    const u64 attrdef_lcn = take(attrdef.size());
    const u64 bitmap_lcn = take(bitmap_bytes);
    const u64 upcase_lcn = take(upcase_bytes);
    const u64 sds_lcn = take(sds_bytes);
    const u64 mft_bitmap_lcn = take(mft_bitmap_bytes);
    const auto clusters_of = [cb](u64 size) { return std::max<u64>(1, (size + cb - 1) / cb); };

    // The $FILE_NAME values of the files, and the places of their data.
    const usize resident_limit = rb - 0x38 - 0x60 - 0x18 - 0x42 - 2 * 255 - 0x78 - 0x18 - 8 - 8;
    for (usize i = 1; i < items.size(); ++i) {
        Item& item = items[i];
        if (!item.folder && (item.size > resident_limit || (!options.small_files_in_records && item.size > 0))) {
            item.clusters = (item.size + cb - 1) / cb;
        } else if (!item.folder) {
            item.resident = true;
        }
    }

    // The folder indexes. Each folder gets the file name entries of its children in collation order.
    std::vector<FolderIndex> indexes(items.size());
    // Each name that is not a valid 8.3 name gets a DOS name ("LONGNA~1.TXT") that no other name of the folder
    // has, as Windows makes them.
    for (usize f = 0; f < items.size(); ++f) {
        if (!items[f].folder) {
            continue;
        }
        std::set<std::u16string> taken;
        std::map<std::string, u32> next_tail;
        for (const usize c : items[f].children) {
            if (dos_name(items[c].name)) {
                taken.insert(items[c].key);
            }
        }
        for (const usize c : items[f].children) {
            Item& item = items[c];
            if (dos_name(item.name)) {
                continue;
            }
            if (dos_name(item.key)) {
                // A name that is a valid 8.3 name in upper case, such as "readme.txt", has one name in the Win32 and
                // DOS name space, as Windows makes it. chkdsk reports a second DOS name that is equal to it.
                taken.insert(item.key);
                continue;
            }
            std::string utf8;
            for (const char16_t ch : item.name) {
                utf8 += ch < 0x80 ? static_cast<char>(ch) : '_';
            }
            const auto plain = fat_short_name(utf8, 0);
            u32& first_tail = next_tail[std::string(plain.data(), plain.size())];
            for (u32 tail = std::max<u32>(first_tail, 1); tail < 1000000; ++tail) {
                first_tail = tail + 1;
                const auto short_name = fat_short_name(utf8, tail);
                std::u16string candidate;
                for (usize i = 0; i < 8 && short_name[i] != ' '; ++i) {
                    candidate += static_cast<char16_t>(static_cast<unsigned char>(short_name[i]));
                }
                if (short_name[8] != ' ') {
                    candidate += u'.';
                    for (usize i = 8; i < 11 && short_name[i] != ' '; ++i) {
                        candidate += static_cast<char16_t>(static_cast<unsigned char>(short_name[i]));
                    }
                }
                if (taken.insert(candidate).second) {
                    item.dos = std::move(candidate);
                    break;
                }
            }
        }
    }
    const auto set_name = [&](Item& item) {
        const u64 parent = reference(items[item.parent].record, sequence_of(items[item.parent].record));
        const u64 time = nt_time(item.modified, options.formatted.valid() ? options.formatted : fallback);
        u64 allocated = 0;
        u32 flags = kDirectoryFlag;
        if (!item.folder) {
            allocated = item.resident ? round_up(item.size, 8) : item.clusters * cb;
            flags = kArchive;
        }
        const u64 size = item.folder ? 0 : item.size;
        item.name_value = file_name(parent, time, allocated, size, flags, item.name, item.dos.empty() ? 3 : 1);
        if (!item.dos.empty()) {
            item.dos_value = file_name(parent, time, allocated, size, flags, item.dos, 2);
        }
    };
    for (usize i = 1; i < items.size(); ++i) {
        set_name(items[i]);
    }

    // The system files and the names of the root and $Extend.
    struct System {
        u64 record;
        std::u16string_view name;
        u64 parent;
        u64 allocated;
        u64 size;
        u32 flags;
    };
    const std::vector<System> system{
        {kMft, u"$MFT", kRoot, l.mft_records * rb, mft_bytes, kHidden | kSystem},
        {kMftMirr, u"$MFTMirr", kRoot, round_up(4 * u64{rb}, cb), 4 * u64{rb}, kHidden | kSystem},
        {kLogFile, u"$LogFile", kRoot, log_bytes, log_bytes, kHidden | kSystem},
        {kVolume, u"$Volume", kRoot, 0, 0, kHidden | kSystem},
        {kAttrDef, u"$AttrDef", kRoot, round_up(attrdef.size(), cb), attrdef.size(), kHidden | kSystem},
        {kRoot, u".", kRoot, 0, 0, kHidden | kSystem | kDirectoryFlag},
        {kBitmapFile, u"$Bitmap", kRoot, round_up(bitmap_bytes, cb), bitmap_bytes, kHidden | kSystem},
        {kBoot, u"$Boot", kRoot, round_up(kBootBytes, cb), kBootBytes, kHidden | kSystem},
        {kBadClus, u"$BadClus", kRoot, 0, 0, kHidden | kSystem},
        {kSecure, u"$Secure", kRoot, 0, 0, kHidden | kSystem | kViewIndexFlag},
        {kUpCase, u"$UpCase", kRoot, round_up(upcase_bytes, cb), upcase_bytes, kHidden | kSystem},
        {kExtend, u"$Extend", kRoot, 0, 0, kHidden | kSystem | kDirectoryFlag},
        {kQuota, u"$Quota", kExtend, 0, 0, kHidden | kSystem | kViewIndexFlag},
        {kObjId, u"$ObjId", kExtend, 0, 0, kHidden | kSystem | kViewIndexFlag},
        {kReparse, u"$Reparse", kExtend, 0, 0, kHidden | kSystem | kViewIndexFlag},
    };
    std::map<u64, std::vector<u8>> system_names;
    for (const auto& s : system) {
        system_names[s.record] =
            file_name(reference(s.parent, sequence_of(s.parent)), now, s.allocated, s.size, s.flags, s.name, 3);
    }

    // The entries of each folder: the root also has the system files and itself, and $Extend its three files.
    const auto sorted_entries = [&](usize folder, std::vector<std::pair<std::u16string, IndexEntry>> extra) {
        std::vector<std::pair<std::u16string, IndexEntry>> list = std::move(extra);
        for (const usize c : items[folder].children) {
            const u64 ref = reference(items[c].record, sequence_of(items[c].record));
            list.emplace_back(items[c].key, name_entry(ref, items[c].name_value));
            if (!items[c].dos.empty()) {
                list.emplace_back(items[c].dos, name_entry(ref, items[c].dos_value));
            }
        }
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<IndexEntry> out;
        out.reserve(list.size());
        for (auto& [key, entry] : list) {
            out.push_back(std::move(entry));
        }
        return out;
    };

    // A folder record holds $STANDARD_INFORMATION (0x60 bytes), $FILE_NAME and $INDEX_ROOT; the space of the root
    // node is what is left. A large index also needs $INDEX_ALLOCATION and $BITMAP.
    const auto root_space = [rb](usize name_attribute_bytes, bool large) -> usize {
        const usize header = align8(0x30 + 2 * (1 + usize{rb} / kStride));
        const usize used = header + 0x60 + name_attribute_bytes + 0x20 + 0x20 + 8;
        const usize extra = large ? 0x50 + 0x28 + 0x10 : 0;
        return used + extra + 0x18 > rb ? 0 : rb - used - extra;
    };
    const auto make_index = [&](usize folder, std::vector<IndexEntry> entries, usize name_bytes) {
        FolderIndex index;
        IndexNode all{entries, -1};
        if (all.bytes() <= root_space(name_bytes, false)) {
            index.root = std::move(all);
            return index;
        }
        index.root = build_tree(std::move(entries), std::max<usize>(root_space(name_bytes, true), 0x18), index.blocks);
        index.lcn = take(index.blocks.size() * kIndexBlock);
        (void)folder;
        return index;
    };
    for (usize i = 0; i < items.size(); ++i) {
        if (!items[i].folder) {
            continue;
        }
        std::vector<std::pair<std::u16string, IndexEntry>> extra;
        if (i == 0) {
            for (const auto& s : system) {
                if (s.parent == kRoot) {
                    extra.emplace_back(upcase(s.name),
                                       name_entry(reference(s.record, sequence_of(s.record)), system_names[s.record]));
                }
            }
        }
        usize name_bytes = align8(0x18 + (i == 0 ? system_names[kRoot].size() : items[i].name_value.size()));
        if (i != 0 && !items[i].dos.empty()) {
            name_bytes += align8(0x18 + items[i].dos_value.size());
        }
        if (root_space(name_bytes, true) == 0) {
            return fail(ErrorCode::invalid_argument, "A folder name is too long for an NTFS folder record");
        }
        indexes[i] = make_index(i, sorted_entries(i, std::move(extra)), name_bytes);
    }
    std::vector<std::pair<std::u16string, IndexEntry>> extend_list;
    for (const auto& s : system) {
        if (s.parent == kExtend) {
            extend_list.emplace_back(upcase(s.name),
                                     name_entry(reference(s.record, sequence_of(s.record)), system_names[s.record]));
        }
    }
    std::sort(extend_list.begin(), extend_list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<IndexEntry> extend_entries;
    for (auto& [key, entry] : extend_list) {
        extend_entries.push_back(std::move(entry));
    }
    const FolderIndex extend_index{IndexNode{std::move(extend_entries), -1}, {}, 0};

    // The data of the files.
    u64 file_bytes = 0;
    for (usize i = 1; i < items.size(); ++i) {
        if (!items[i].folder && !items[i].resident) {
            items[i].lcn = take(items[i].size);
            file_bytes += items[i].size;
        }
    }
    if (next > l.clusters) {
        return fail(ErrorCode::invalid_argument, "The files do not fit on the NTFS volume");
    }
    report.used_clusters = next;

    // The records.
    std::vector<u8> mft(sz(mft_bytes), 0);
    const auto put_record = [&mft, rb](u64 number, std::vector<u8> record) {
        std::copy(record.begin(), record.end(), mft.begin() + static_cast<std::ptrdiff_t>(number * rb));
    };
    const auto si_system = standard_information(now, kHidden | kSystem);
    const auto si_view = standard_information(now, kHidden | kSystem | kViewIndexFlag);
    const auto data_record = [&](u64 number, std::vector<Run> runs, u64 size, u64 initialized) -> Result<void> {
        Record r(rb, number, kInUse);
        if (auto a = r.resident(kStandardInformation, {}, si_system); !a.ok()) {
            return a;
        }
        if (auto a = r.resident(kFileName, {}, system_names[number], true); !a.ok()) {
            return a;
        }
        if (auto a = r.non_resident(kData, {}, runs, size, initialized, cb); !a.ok()) {
            return a;
        }
        put_record(number, r.finish());
        return {};
    };
    const auto index_attributes = [&](Record& r, u32 indexed_type, u32 collation, std::u16string_view name,
                                      const FolderIndex& index) -> Result<void> {
        const bool large = !index.blocks.empty();
        const auto root = index_root(indexed_type, collation, index.root, large, vcn_per_block, cb);
        if (auto a = r.resident(kIndexRoot, name, root); !a.ok()) {
            return a;
        }
        if (large) {
            const u64 clusters = index.blocks.size() * kIndexBlock / cb;
            if (auto a = r.non_resident(kIndexAllocation, name, {{index.lcn, clusters}},
                                        index.blocks.size() * kIndexBlock, index.blocks.size() * kIndexBlock, cb);
                !a.ok()) {
                return a;
            }
            std::vector<u8> bits(align8((index.blocks.size() + 7) / 8), 0);
            for (usize b = 0; b < index.blocks.size(); ++b) {
                bits[b / 8] = static_cast<u8>(bits[b / 8] | (1U << (b % 8)));
            }
            if (auto a = r.resident(kBitmap, name, bits); !a.ok()) {
                return a;
            }
        }
        return {};
    };
    const auto check = [](const Result<void>& r) { return r.ok(); };

    // $MFT: the data and the bitmap of the records in use (0 to 15, $Extend files, and the files).
    std::vector<u8> mft_bitmap(sz(mft_bitmap_bytes), 0);
    const auto mark_record = [&mft_bitmap](u64 n) {
        mft_bitmap[sz(n / 8)] = static_cast<u8>(mft_bitmap[sz(n / 8)] | (1U << (n % 8)));
    };
    for (u64 n = 0; n < 16; ++n) {
        mark_record(n);
    }
    for (const u64 n : {u64{kQuota}, u64{kObjId}, u64{kReparse}}) {
        mark_record(n);
    }
    for (usize i = 1; i < items.size(); ++i) {
        mark_record(items[i].record);
    }
    {
        Record r(rb, kMft, kInUse);
        bool ok = check(r.resident(kStandardInformation, {}, si_system)) &&
                  check(r.resident(kFileName, {}, system_names[kMft], true)) &&
                  check(r.non_resident(kData, {}, {{l.mft_lcn, mft_bytes / cb}}, mft_bytes, mft_bytes, cb)) &&
                  check(r.non_resident(kBitmap, {}, {{mft_bitmap_lcn, clusters_of(mft_bitmap_bytes)}}, mft_bitmap_bytes,
                                       mft_bitmap_bytes, cb));
        if (!ok) {
            return fail(ErrorCode::invalid_argument, "The $MFT record is full");
        }
        put_record(kMft, r.finish());
    }
    const u64 mirror_bytes = 4 * u64{rb};
    if (auto a = data_record(kMftMirr, {{l.mirror_lcn, clusters_of(mirror_bytes)}}, mirror_bytes, mirror_bytes);
        !a.ok()) {
        return a.error();
    }
    if (auto a = data_record(kLogFile, {{log_lcn, log_bytes / cb}}, log_bytes, log_bytes); !a.ok()) {
        return a.error();
    }
    {
        Record r(rb, kVolume, kInUse);
        std::vector<u8> name(label.size() * 2);
        for (usize i = 0; i < label.size(); ++i) {
            put16(&name[i * 2], label[i]);
        }
        std::vector<u8> info(12, 0);
        info[8] = 3;
        info[9] = 1;
        const bool ok = check(r.resident(kStandardInformation, {}, si_system)) &&
                        check(r.resident(kFileName, {}, system_names[kVolume], true)) &&
                        check(r.resident(kVolumeName, {}, name)) && check(r.resident(kVolumeInformation, {}, info)) &&
                        check(r.resident(kData, {}, {}));
        if (!ok) {
            return fail(ErrorCode::invalid_argument, "The $Volume record is full");
        }
        put_record(kVolume, r.finish());
    }
    if (auto a = data_record(kAttrDef, {{attrdef_lcn, clusters_of(attrdef.size())}}, attrdef.size(), attrdef.size());
        !a.ok()) {
        return a.error();
    }
    if (auto a = data_record(kBitmapFile, {{bitmap_lcn, clusters_of(bitmap_bytes)}}, bitmap_bytes, bitmap_bytes);
        !a.ok()) {
        return a.error();
    }
    if (auto a = data_record(kBoot, {{boot_lcn, clusters_of(kBootBytes)}}, kBootBytes, kBootBytes); !a.ok()) {
        return a.error();
    }
    {
        Record r(rb, kBadClus, kInUse);
        const u64 volume_bytes = l.clusters * cb;
        const bool ok =
            check(r.resident(kStandardInformation, {}, si_system)) &&
            check(r.resident(kFileName, {}, system_names[kBadClus], true)) && check(r.resident(kData, {}, {})) &&
            check(r.non_resident(kData, u"$Bad", {{std::nullopt, l.clusters}}, volume_bytes, volume_bytes, cb));
        if (!ok) {
            return fail(ErrorCode::invalid_argument, "The $BadClus record is full");
        }
        put_record(kBadClus, r.finish());
    }
    {
        // $Secure: one descriptor in $SDS (and its copy at +256 KiB), with its $SDH and $SII entries.
        std::array<u8, 20> header{};
        put32(&header[0], sd_hash);
        put32(&header[4], kSecurityId);
        put64(&header[8], 0);
        put32(&header[16], sds_entry);
        std::array<u8, 8> sdh_key{};
        put32(&sdh_key[0], sd_hash);
        put32(&sdh_key[4], kSecurityId);
        auto sdh = view_entry(sdh_key, header, 0x30);
        sdh.bytes[0x2C] = 'I';
        sdh.bytes[0x2E] = 'I';
        std::array<u8, 4> sii_key{};
        put32(&sii_key[0], kSecurityId);
        const auto sii = view_entry(sii_key, header, 0x28);
        Record r(rb, kSecure, kInUse | kViewIndexRecord);
        const FolderIndex sdh_index{IndexNode{{sdh}, -1}, {}, 0};
        const FolderIndex sii_index{IndexNode{{sii}, -1}, {}, 0};
        const bool ok =
            check(r.resident(kStandardInformation, {}, si_system)) &&
            check(r.resident(kFileName, {}, system_names[kSecure], true)) &&
            check(r.non_resident(kData, u"$SDS", {{sds_lcn, clusters_of(sds_bytes)}}, sds_bytes, sds_bytes, cb)) &&
            check(index_attributes(r, 0, kCollateSecurityHash, u"$SDH", sdh_index)) &&
            check(index_attributes(r, 0, kCollateUlong, u"$SII", sii_index));
        if (!ok) {
            return fail(ErrorCode::invalid_argument, "The $Secure record is full");
        }
        put_record(kSecure, r.finish());
    }
    if (auto a = data_record(kUpCase, {{upcase_lcn, clusters_of(upcase_bytes)}}, upcase_bytes, upcase_bytes); !a.ok()) {
        return a.error();
    }
    const auto folder_record = [&](u64 number, std::span<const u8> si, std::span<const u8> name,
                                   std::span<const u8> dos, const FolderIndex& index) -> Result<void> {
        Record r(rb, number, kInUse | kDirectoryRecord);
        if (auto a = r.resident(kStandardInformation, {}, si); !a.ok()) {
            return a;
        }
        if (auto a = r.resident(kFileName, {}, name, true); !a.ok()) {
            return a;
        }
        if (!dos.empty()) {
            if (auto a = r.resident(kFileName, {}, dos, true); !a.ok()) {
                return a;
            }
            r.set_links(2);
        }
        if (auto a = index_attributes(r, kFileName, kCollateFileName, u"$I30", index); !a.ok()) {
            return a;
        }
        put_record(number, r.finish());
        return {};
    };
    if (auto a = folder_record(kRoot, si_system, system_names[kRoot], {}, indexes[0]); !a.ok()) {
        return a.error();
    }
    if (auto a = folder_record(kExtend, si_system, system_names[kExtend], {}, extend_index); !a.ok()) {
        return a.error();
    }
    const auto view_record = [&](u64 number, std::vector<std::pair<std::u16string_view, u32>> views) -> Result<void> {
        Record r(rb, number, kInUse | kExtensionRecord | kViewIndexRecord);
        if (auto a = r.resident(kStandardInformation, {}, si_view); !a.ok()) {
            return a;
        }
        if (auto a = r.resident(kFileName, {}, system_names[number], true); !a.ok()) {
            return a;
        }
        for (const auto& [name, collation] : views) {
            if (auto a = index_attributes(r, 0, collation, name, FolderIndex{}); !a.ok()) {
                return a;
            }
        }
        put_record(number, r.finish());
        return {};
    };
    for (const auto& [number, views] : std::vector<std::pair<u64, std::vector<std::pair<std::u16string_view, u32>>>>{
             {kQuota, {{u"$O", kCollateSid}, {u"$Q", kCollateUlong}}},
             {kObjId, {{u"$O", kCollateUlongs}}},
             {kReparse, {{u"$R", kCollateUlongs}}}}) {
        if (auto a = view_record(number, views); !a.ok()) {
            return a.error();
        }
    }
    // The records 12 to 15 are kept for the system: they are in use, with $STANDARD_INFORMATION and an empty $DATA,
    // and no name. The records that are not in use are empty records.
    for (u64 n = 12; n < 16; ++n) {
        Record r(rb, n, kInUse);
        r.set_links(0);
        if (!check(r.resident(kStandardInformation, {}, si_system)) || !check(r.resident(kData, {}, {}))) {
            return fail(ErrorCode::invalid_argument, "The NTFS record is too small");
        }
        put_record(n, r.finish());
    }
    for (u64 n = 0; n < l.mft_records; ++n) {
        if (std::memcmp(&mft[sz(n * rb)], "FILE", 4) != 0) {
            put_record(n, Record(rb, n, 0).finish());
        }
    }
    for (usize i = 1; i < items.size(); ++i) {
        const Item& item = items[i];
        const auto si =
            standard_information(nt_time(item.modified, options.formatted.valid() ? options.formatted : fallback),
                                 item.folder ? 0 : kArchive);
        if (item.folder) {
            if (auto a = folder_record(item.record, si, item.name_value, item.dos_value, indexes[i]); !a.ok()) {
                return a.error();
            }
            continue;
        }
        Record r(rb, item.record, kInUse);
        bool ok =
            check(r.resident(kStandardInformation, {}, si)) && check(r.resident(kFileName, {}, item.name_value, true));
        if (ok && !item.dos.empty()) {
            ok = check(r.resident(kFileName, {}, item.dos_value, true));
            r.set_links(2);
        }
        if (ok && item.resident) {
            std::vector<u8> data(sz(item.size));
            if (item.size > 0) {
                const auto& node = nodes[static_cast<usize>(item.node)];
                if (!node.read) {
                    return fail(ErrorCode::invalid_argument, node.path + " has no data");
                }
                if (auto got = node.read(0, data); !got.ok()) {
                    return got.error();
                }
            }
            ok = check(r.resident(kData, {}, data));
        } else if (ok) {
            ok = check(r.non_resident(kData, {}, {{item.lcn, item.clusters}}, item.size, item.size, cb));
        }
        if (!ok) {
            return fail(ErrorCode::invalid_argument, "A file record is full");
        }
        put_record(item.record, r.finish());
    }

    // The writes: $Boot and the copy of the boot sector, $MFT, $MFTMirr, $LogFile, $AttrDef, $Bitmap, $UpCase,
    // $SDS, the MFT bitmap, the INDX blocks, then the files.
    const auto write_at = [&drive, offset, cb](u64 lcn, std::span<const u8> data) -> Result<void> {
        std::vector<u8> whole(sz(round_up(data.size(), cb)), 0);
        std::copy(data.begin(), data.end(), whole.begin());
        return drive.write(offset + lcn * cb, whole);
    };
    std::vector<u8> boot(sz(kBootBytes), 0);
    const auto first = boot_sector(l, options);
    std::copy(first.begin(), first.end(), boot.begin());
    if (auto w = write_at(boot_lcn, boot); !w.ok()) {
        return w.error();
    }
    if (auto w = drive.write(offset + bytes - ss, first); !w.ok()) {
        return w.error();
    }
    if (auto w = write_at(l.mft_lcn, mft); !w.ok()) {
        return w.error();
    }
    if (auto w = write_at(l.mirror_lcn, std::span<const u8>(mft).first(sz(mirror_bytes))); !w.ok()) {
        return w.error();
    }
    {
        const std::vector<u8> ff(sz(std::min<u64>(log_bytes, kPart)), 0xFF);
        for (u64 at = 0; at < log_bytes; at += ff.size()) {
            const usize n = static_cast<usize>(std::min<u64>(ff.size(), log_bytes - at));
            if (auto w = drive.write(offset + log_lcn * cb + at, std::span<const u8>(ff).first(n)); !w.ok()) {
                return w.error();
            }
        }
    }
    if (auto w = write_at(attrdef_lcn, attrdef); !w.ok()) {
        return w.error();
    }
    {
        std::vector<u8> bitmap(sz(bitmap_bytes), 0);
        // The clusters in use, and the bits after the last cluster of the volume, which are set as Windows sets them.
        const auto mark = [&bitmap](u64 c) {
            bitmap[sz(c / 8)] = static_cast<u8>(bitmap[sz(c / 8)] | (1U << (c % 8)));
        };
        for (u64 c = 0; c < next; ++c) {
            mark(c);
        }
        for (u64 c = l.clusters; c < bitmap_bytes * 8; ++c) {
            mark(c);
        }
        if (auto w = write_at(bitmap_lcn, bitmap); !w.ok()) {
            return w.error();
        }
    }
    {
        std::vector<u8> table(sz(upcase_bytes));
        const auto& upper = ntfs_upcase_table();
        for (usize i = 0; i < upper.size(); ++i) {
            put16(&table[i * 2], upper[i]);
        }
        if (auto w = write_at(upcase_lcn, table); !w.ok()) {
            return w.error();
        }
    }
    {
        std::vector<u8> sds(sz(sds_bytes), 0);
        for (const u64 at : {u64{0}, kSdsMirror}) {
            put32(&sds[sz(at)], sd_hash);
            put32(&sds[sz(at + 4)], kSecurityId);
            put64(&sds[sz(at + 8)], 0);
            put32(&sds[sz(at + 16)], sds_entry);
            std::copy(sd.begin(), sd.end(), sds.begin() + static_cast<std::ptrdiff_t>(at + 0x14));
        }
        if (auto w = write_at(sds_lcn, sds); !w.ok()) {
            return w.error();
        }
    }
    if (auto w = write_at(mft_bitmap_lcn, mft_bitmap); !w.ok()) {
        return w.error();
    }
    for (const auto& index : indexes) {
        for (usize b = 0; b < index.blocks.size(); ++b) {
            const auto block = index_block(index.blocks[b], b * vcn_per_block, vcn_per_block);
            if (auto w = drive.write(offset + index.lcn * cb + b * kIndexBlock, block); !w.ok()) {
                return w.error();
            }
        }
    }
    std::vector<u8> buffer(kPart);
    u64 done = 0;
    std::vector<usize> file_items(nodes.size(), 0);
    for (usize i = 1; i < items.size(); ++i) {
        if (items[i].node >= 0) {
            file_items[static_cast<usize>(items[i].node)] = i;
        }
    }
    for (usize n = 0; n < nodes.size(); ++n) {
        if (nodes[n].folder) {
            continue;
        }
        const Item& item = items[file_items[n]];
        const auto& node = nodes[n];
        NtfsPlacement place;
        place.path = node.path;
        place.record = item.record;
        place.size = item.size;
        place.offset = item.resident ? 0 : item.lcn * cb;
        for (u64 at = 0; !item.resident && at < item.size; at += buffer.size()) {
            if (stopped(cancel)) {
                return fail(ErrorCode::conflict, "The write was cancelled");
            }
            const u64 data = std::min<u64>(buffer.size(), item.size - at);
            const u64 whole = round_up(data, cb);
            std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(data),
                      buffer.begin() + static_cast<std::ptrdiff_t>(whole), u8{0});
            if (!node.read) {
                return fail(ErrorCode::invalid_argument, node.path + " has no data");
            }
            if (auto r = node.read(at, std::span<u8>(buffer).first(static_cast<usize>(data))); !r.ok()) {
                return r.error();
            }
            if (auto w = drive.write(offset + place.offset + at,
                                     std::span<const u8>(buffer).first(static_cast<usize>(whole)));
                !w.ok()) {
                return w.error();
            }
            done += data;
            if (progress && file_bytes > 0) {
                progress(static_cast<f64>(done) / static_cast<f64>(file_bytes));
            }
        }
        report.files.push_back(std::move(place));
    }
    if (progress) {
        progress(1.0);
    }
    return report;
}

}  // namespace dc::fs
