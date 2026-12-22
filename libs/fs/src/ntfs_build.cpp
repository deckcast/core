// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ntfs_build.hpp"
#include "date_time.hpp"

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>

#include <algorithm>
#include <array>

namespace dc::fs::ntfs_detail {

/// Gives the NTFS time of a date: the 100 ns intervals from 1601-01-01 UTC. A date that is not set gives the
/// fallback.
u64 nt_time(const DateTime& d, const DateTime& fallback) noexcept {
    DateTime t = d.valid() ? d : fallback;
    t.month = std::clamp(t.month, 1, 12);
    t.day = std::clamp(t.day, 1, 31);
    const s64 since_1601 = detail::seconds_of_date(t) - s64{t.utc_offset_min} * 60 + 11644473600LL;
    return since_1601 < 0 ? 0 : static_cast<u64>(since_1601) * 10000000ULL;
}

/// Puts the common header, the name and then the value.
std::vector<u8> resident_attribute(u32 type, std::u16string_view name, std::span<const u8> value, bool indexed,
                                   u16 id) {
    const usize value_offset = align8(0x18 + name.size() * 2);
    std::vector<u8> a(align8(value_offset + value.size()), 0);
    put32(&a[0], type);
    put32(&a[0x04], a.size());
    a[0x09] = static_cast<u8>(name.size());
    put16(&a[0x0A], 0x18);
    put16(&a[0x0E], id);
    for (usize i = 0; i < name.size(); ++i) {
        put16(&a[0x18 + 2 * i], name[i]);
    }
    put32(&a[0x10], value.size());
    put16(&a[0x14], value_offset);
    a[0x16] = indexed ? 1 : 0;
    std::copy(value.begin(), value.end(), a.begin() + static_cast<std::ptrdiff_t>(value_offset));
    return a;
}

/// Puts the common header, the name, the sizes and then the run list.
std::vector<u8> non_resident_attribute(u32 type, std::u16string_view name, std::span<const detail::NtfsRunSpec> runs,
                                       u64 data_size, u64 initialized, u64 cluster_bytes, u16 id) {
    const auto list = detail::encode_ntfs_runs(runs);
    const usize list_offset = align8(0x40 + name.size() * 2);
    std::vector<u8> a(align8(list_offset + list.size()), 0);
    put32(&a[0], type);
    put32(&a[0x04], a.size());
    a[0x08] = 1;
    a[0x09] = static_cast<u8>(name.size());
    put16(&a[0x0A], 0x40);
    put16(&a[0x0E], id);
    for (usize i = 0; i < name.size(); ++i) {
        put16(&a[0x40 + 2 * i], name[i]);
    }
    u64 clusters = 0;
    for (const auto& run : runs) {
        clusters += run.length;
    }
    put64(&a[0x10], 0);
    put64(&a[0x18], clusters == 0 ? 0 : clusters - 1);
    put16(&a[0x20], list_offset);
    put64(&a[0x28], clusters * cluster_bytes);
    put64(&a[0x30], data_size);
    put64(&a[0x38], initialized);
    std::copy(list.begin(), list.end(), a.begin() + static_cast<std::ptrdiff_t>(list_offset));
    return a;
}

/// Makes a $STANDARD_INFORMATION value (NTFS 3.x, 72 bytes).
std::vector<u8> standard_information(u64 time, u32 attributes, u32 security_id) {
    std::vector<u8> v(0x48, 0);
    for (usize i = 0; i < 4; ++i) {
        put64(&v[i * 8], time);
    }
    put32(&v[0x20], attributes);
    put32(&v[0x34], security_id);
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
IndexNode build_tree(std::vector<IndexEntry> entries, usize root_space, std::vector<IndexNode>& blocks,
                     usize block_bytes) {
    IndexNode top{std::move(entries), -1};
    const usize block_space = block_bytes - index_header_bytes(block_bytes);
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
std::vector<u8> index_block(const IndexNode& node, u64 vcn, u64 vcn_per_block, usize block_bytes) {
    std::vector<u8> b(block_bytes, 0);
    std::memcpy(b.data(), "INDX", 4);
    put16(&b[0x04], 0x28);
    put16(&b[0x06], 1 + block_bytes / kStride);
    put64(&b[0x10], vcn);
    const usize entries = index_header_bytes(block_bytes);
    const usize length = put_entries(node, &b[entries], vcn_per_block);
    put32(&b[0x18], entries - 0x18);
    put32(&b[0x1C], entries - 0x18 + length);
    put32(&b[0x20], block_bytes - 0x18);
    bool children = node.end_child >= 0;
    b[0x24] = children ? 1 : 0;
    detail::protect_ntfs_block(b, 0x28, 1);
    return b;
}

/// Makes an $INDEX_ROOT value with a node.
std::vector<u8> index_root(u32 indexed_type, u32 collation, const IndexNode& node, bool large, u64 vcn_per_block,
                           u32 cluster_bytes, usize block_bytes) {
    std::vector<u8> v(0x20 + node.bytes(), 0);
    put32(&v[0x00], indexed_type);
    put32(&v[0x04], collation);
    put32(&v[0x08], block_bytes);
    // Clusters, or units of 512 bytes when a cluster is larger than a block.
    v[0x0C] = static_cast<u8>(block_bytes >= cluster_bytes ? block_bytes / cluster_bytes : block_bytes / kStride);
    const usize length = put_entries(node, &v[0x20], vcn_per_block);
    put32(&v[0x10], 0x10);
    put32(&v[0x14], 0x10 + length);
    put32(&v[0x18], 0x10 + length);
    v[0x1C] = large ? 1 : 0;
    return v;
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

/// Makes a self-relative security descriptor: the owner and the group are the Administrators group, and the
/// DACL lets Everyone and SYSTEM do all, with inheritance to the files and folders in a folder.
static std::vector<u8> security_descriptor() {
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

/// Puts the entry at the start of the block and of the copy.
std::vector<u8> security_stream() {
    const auto sd = security_descriptor();
    const usize entry = kSdsHeader + sd.size();
    std::vector<u8> sds(kSdsBlockBytes + entry, 0);
    for (const usize at : {usize{0}, kSdsBlockBytes}) {
        put32(&sds[at], ntfs_security_hash(sd));
        put32(&sds[at + 4], kSecurityId);
        put64(&sds[at + 8], 0);
        put32(&sds[at + 16], entry);
        std::copy(sd.begin(), sd.end(), sds.begin() + static_cast<std::ptrdiff_t>(at + kSdsHeader));
    }
    return sds;
}

/// The key of $SDH is the hash and the ID; the key of $SII is the ID.
IndexEntry security_entry(std::span<const u8> header, bool by_hash) {
    if (!by_hash) {
        return view_entry(header.subspan(4, 4), header, 0x28);
    }
    auto entry = view_entry(header.first(8), header, 0x30);
    entry.bytes[0x2C] = 'I';  // Windows writes "II" in the free bytes of the entry.
    entry.bytes[0x2E] = 'I';
    return entry;
}

/// Tries the FAT short names of the name (non-ASCII characters become '_') with each tail until one is free.
std::u16string make_dos_name(std::u16string_view name, u32& first_tail,
                             const std::function<bool(const std::u16string&)>& taken) {
    std::string utf8;
    for (const char16_t ch : name) {
        utf8 += ch < 0x80 ? static_cast<char>(ch) : '_';
    }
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
        if (!taken(candidate)) {
            return candidate;
        }
    }
    return {};
}

}  // namespace dc::fs::ntfs_detail
