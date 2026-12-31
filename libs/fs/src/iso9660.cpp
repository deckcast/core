// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include "le_bytes.hpp"
#include "text_codec.hpp"

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <set>
#include <utility>

namespace dc::fs {

using detail::le16;
using detail::le32;
using detail::utf16_bytes_to_utf8;

namespace {

/// The block size of ISO 9660 volumes that the reader supports.
constexpr u32 kBlock = 2048;
/// The first volume descriptor is in block 16 of the session.
constexpr u64 kFirstDescriptor = 16;
/// The reader stops after this many volume descriptors without a terminator.
constexpr int kMaxDescriptors = 64;

/// The volume descriptor types.
enum DescriptorType : u8 { kBoot = 0, kPrimary = 1, kSupplementary = 2, kPartition = 3, kTerminator = 255 };

/// The flags of a directory record.
enum RecordFlag : u8 { kHidden = 0x01, kDirectory = 0x02, kMultiExtent = 0x80 };

/// Gives a text field with the spaces at the end removed.
std::string trim_text(const u8* p, usize n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

/// Gives a Joliet text field with the spaces at the end removed.
std::string trim_joliet(const u8* p, usize n) {
    std::string s = joliet_to_utf8(std::span<const u8>(p, n & ~static_cast<usize>(1)));
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

/// Removes the ";1" version from a name, and the dot at the end of a name without an extension.
std::string clean_name(std::string name) {
    if (const auto semi = name.rfind(';'); semi != std::string::npos) {
        name.erase(semi);
    }
    if (!name.empty() && name.back() == '.') {
        name.pop_back();
    }
    return name;
}

/// The fields of one directory record.
struct Record {
    std::string raw_name;  ///< The name bytes: ISO text, or Joliet UCS-2.
    u64 block{0};
    u64 length{0};
    u8 flags{0};
    DateTime date;
    bool self_or_parent{false};
    std::vector<u8> system_use;  ///< The System Use area after the name (Rock Ridge and other SUSP entries).
};

/// Parses the record at the start of bytes. The caller checks that bytes holds the whole record.
std::optional<Record> parse_record(std::span<const u8> bytes) {
    const usize len = bytes[0];
    if (len < 34 || len > bytes.size()) {
        return std::nullopt;
    }
    const usize name_len = bytes[32];
    if (33 + name_len > len) {
        return std::nullopt;
    }
    Record r;
    r.block = static_cast<u64>(le32(&bytes[2])) + bytes[1];
    r.length = le32(&bytes[10]);
    r.flags = bytes[25];
    r.date = parse_record_date(std::span<const u8, 7>(&bytes[18], 7));
    r.self_or_parent = name_len == 1 && (bytes[33] == 0 || bytes[33] == 1);
    r.raw_name.assign(reinterpret_cast<const char*>(&bytes[33]), name_len);
    // A pad byte follows a name of even length, so that the System Use area starts at an even offset.
    const usize system_use = 33 + name_len + (name_len % 2 == 0 ? 1 : 0);
    if (system_use < len) {
        r.system_use.assign(bytes.begin() + static_cast<std::ptrdiff_t>(system_use),
                            bytes.begin() + static_cast<std::ptrdiff_t>(len));
    }
    return r;
}

/// Takes the attributes and the file number from the 14-byte CD-ROM XA record of a System Use area. The record has the
/// owner (4 bytes), the attributes, "XA" and the file number.
void apply_xa(std::span<const u8> system_use, Entry& e) {
    constexpr usize kXaRecordBytes = 14;
    if (system_use.size() >= kXaRecordBytes && system_use[6] == 'X' && system_use[7] == 'A') {
        e.xa_attributes = detail::be16(&system_use[4]);
        e.xa_file = system_use[8];
    }
}

/// Gives the entry of a record with the name in UTF-8.
Entry to_entry(const Record& r, bool joliet) {
    Entry e;
    if (joliet) {
        const auto* p = reinterpret_cast<const u8*>(r.raw_name.data());
        e.name = clean_name(joliet_to_utf8(std::span<const u8>(p, r.raw_name.size())));
    } else {
        e.name = clean_name(r.raw_name);
    }
    e.folder = (r.flags & kDirectory) != 0;
    e.hidden = (r.flags & kHidden) != 0;
    e.size = r.length;
    e.modified = r.date;
    e.extents.push_back({r.block, r.length});
    apply_xa(r.system_use, e);
    return e;
}

/// Reads two text digits. Gives -1 for a character that is not a digit.
int digits(const u8* p, int n) noexcept {
    int v = 0;
    for (int i = 0; i < n; ++i) {
        if (p[i] < '0' || p[i] > '9') {
            return -1;
        }
        v = v * 10 + (p[i] - '0');
    }
    return v;
}

}  // namespace

/// Reads year since 1900, month, day, hour, minute, second and the offset in 15-minute units.
DateTime parse_record_date(std::span<const u8, 7> b) noexcept {
    DateTime d;
    if (b[1] == 0 || b[1] > 12 || b[2] == 0 || b[2] > 31) {
        return d;
    }
    d.year = 1900 + b[0];
    d.month = b[1];
    d.day = b[2];
    d.hour = std::min<int>(b[3], 23);
    d.minute = std::min<int>(b[4], 59);
    d.second = std::min<int>(b[5], 59);
    d.utc_offset_min = static_cast<int>(static_cast<s8>(b[6])) * 15;
    return d;
}

/// Reads "YYYYMMDDHHMMSScc" and the offset in 15-minute units. Year 0 means that the date is not set.
DateTime parse_volume_date(std::span<const u8, 17> b) noexcept {
    DateTime d;
    const int year = digits(&b[0], 4);
    const int month = digits(&b[4], 2);
    const int day = digits(&b[6], 2);
    if (year <= 0 || month < 1 || month > 12 || day < 1 || day > 31) {
        return d;
    }
    d.year = year;
    d.month = month;
    d.day = day;
    d.hour = std::clamp(digits(&b[8], 2), 0, 23);
    d.minute = std::clamp(digits(&b[10], 2), 0, 59);
    d.second = std::clamp(digits(&b[12], 2), 0, 59);
    d.utc_offset_min = static_cast<int>(static_cast<s8>(b[16])) * 15;
    return d;
}

/// Joins surrogate pairs. A lone surrogate becomes U+FFFD.
std::string joliet_to_utf8(std::span<const u8> bytes) {
    return utf16_bytes_to_utf8(bytes, true);
}

/// Reads block 16 of the session and compares the standard identifier.
bool has_iso9660(BlockSource& source, u64 session_start) {
    if (source.block_size() != kBlock || source.block_count() <= session_start + kFirstDescriptor) {
        return false;
    }
    std::array<u8, kBlock> block{};
    if (!source.read(session_start + kFirstDescriptor, 1, block).ok()) {
        return false;
    }
    return std::memcmp(&block[1], "CD001", 5) == 0;
}

/// Keeps the source and the options.
IsoVolume::IsoVolume(BlockSource& source, IsoOptions options) noexcept : source_(&source), options_(options) {}

namespace {

/// One volume descriptor that has a folder tree.
struct TreeDescriptor {
    IsoTree tree;
    Record root;
    std::array<u8, kBlock> bytes{};
};

/// Gives the Joliet level of a supplementary volume descriptor from its escape sequence, or 0 when it is not Joliet.
int joliet_level_of(std::span<const u8, kBlock> block) noexcept {
    if (block[88] != '%' || block[89] != '/') {
        return 0;
    }
    switch (block[90]) {
        case '@': return 1;
        case 'C': return 2;
        case 'E': return 3;
        default: return 0;
    }
}

/// Gives the tree of a primary or supplementary volume descriptor at a block of the source.
IsoTree tree_of(std::span<const u8, kBlock> block, u64 at) noexcept {
    IsoTree tree;
    tree.descriptor = at;
    if (block[0] == kPrimary) {
        return tree;
    }
    tree.joliet_level = joliet_level_of(block);
    // Version 2 of the descriptor is the enhanced volume descriptor of ISO 9660:1999.
    tree.kind = tree.joliet_level != 0 ? IsoTreeKind::joliet
                : block[6] == 2        ? IsoTreeKind::enhanced
                                       : IsoTreeKind::supplementary;
    return tree;
}

/// Reads the identifiers of a volume descriptor. An empty identifier keeps the value that info has.
void read_identifiers(std::span<const u8, kBlock> block, bool joliet, VolumeInfo& info) {
    struct Field {
        std::string* text;
        usize offset;
        usize size;
    };
    const std::array<Field, 9> fields{{{&info.system, 8, 32},
                                       {&info.label, 40, 32},
                                       {&info.volume_set, 190, 128},
                                       {&info.publisher, 318, 128},
                                       {&info.preparer, 446, 128},
                                       {&info.application, 574, 128},
                                       {&info.copyright_file, 702, 37},
                                       {&info.abstract_file, 739, 37},
                                       {&info.bibliographic_file, 776, 37}}};
    for (const auto& field : fields) {
        auto text =
            joliet ? trim_joliet(&block[field.offset], field.size) : trim_text(&block[field.offset], field.size);
        if (!text.empty()) {
            *field.text = std::move(text);
        }
    }
}

/// Reads the facts of the primary volume descriptor.
void read_primary(std::span<const u8, kBlock> block, VolumeInfo& info) {
    read_identifiers(block, false, info);
    info.block_count = le32(&block[80]);
    info.block_size = le16(&block[128]);
    info.created = parse_volume_date(block.subspan<813, 17>());
    info.modified = parse_volume_date(block.subspan<830, 17>());
    info.expires = parse_volume_date(block.subspan<847, 17>());
    info.effective = parse_volume_date(block.subspan<864, 17>());
}

/// Gives the bytes to skip in each System Use area when the root folder has Rock Ridge: its "." record then starts the
/// area with an SP entry (SUSP). Gives nothing for a volume without Rock Ridge.
Result<std::optional<usize>> find_rock_ridge(BlockSource& source, const Record& root) {
    std::optional<usize> skip;
    if (root.block >= source.block_count()) {
        return skip;
    }
    std::array<u8, kBlock> block{};
    if (auto ok = source.read(root.block, 1, block); !ok.ok()) {
        return ok.error();
    }
    const auto self = parse_record(block);
    if (self && self->system_use.size() >= 7 && self->system_use[0] == 'S' && self->system_use[1] == 'P' &&
        self->system_use[4] == 0xBE && self->system_use[5] == 0xEF) {
        skip = self->system_use[6];
    }
    return skip;
}

/// Gives the index of the tree to open: the tree of the options, else the first tree of the kind that the options
/// prefer, else the first tree.
Result<usize> choose_tree(const std::vector<IsoTree>& trees, const IsoOptions& options) {
    if (options.tree) {
        if (*options.tree >= trees.size()) {
            return Error{ErrorCode::not_found, "The volume has no folder tree " + std::to_string(*options.tree + 1)};
        }
        return *options.tree;
    }
    /// Finds the first tree of a kind.
    const auto first = [&trees](IsoTreeKind kind) {
        return std::find_if(trees.begin(), trees.end(), [kind](const IsoTree& tree) { return tree.kind == kind; });
    };
    if (const auto it = first(IsoTreeKind::rock_ridge); options.prefer_rock_ridge && it != trees.end()) {
        return static_cast<usize>(it - trees.begin());
    }
    if (const auto it = first(IsoTreeKind::joliet); options.prefer_joliet && it != trees.end()) {
        return static_cast<usize>(it - trees.begin());
    }
    return usize{0};
}

}  // namespace

/// Reads the volume descriptors until the terminator, lists their folder trees and takes the root of one tree.
Result<IsoVolume> open_iso9660(BlockSource& source, const IsoOptions& options) {
    if (source.block_size() != kBlock) {
        return Error{ErrorCode::unsupported, "ISO 9660 needs 2048-byte blocks."};
    }
    IsoVolume volume(source, options);
    auto& info = volume.info_;
    std::vector<TreeDescriptor> descriptors;
    bool has_primary = false;
    for (int i = 0; i < kMaxDescriptors; ++i) {
        const u64 at = options.session_start + kFirstDescriptor + static_cast<u64>(i);
        if (at >= source.block_count()) {
            break;
        }
        std::array<u8, kBlock> block{};
        if (auto ok = source.read(at, 1, block); !ok.ok()) {
            return ok.error();
        }
        if (std::memcmp(&block[1], "CD001", 5) != 0 || block[0] == kTerminator) {
            break;
        }
        const bool primary = block[0] == kPrimary;
        // A second primary descriptor is a copy of the first one.
        if ((!primary && block[0] != kSupplementary) || (primary && has_primary)) {
            continue;
        }
        if (primary) {
            has_primary = true;
            read_primary(block, info);
        }
        auto root = parse_record(std::span<const u8>(&block[156], 34));
        if (root && (root->flags & kDirectory) != 0) {
            descriptors.push_back({tree_of(block, at), std::move(*root), block});
        }
    }
    if (!has_primary) {
        return Error{ErrorCode::parse, "The source has no ISO 9660 primary volume descriptor."};
    }
    if (info.block_size != kBlock) {
        return Error{ErrorCode::unsupported, "The volume uses " + std::to_string(info.block_size) +
                                                 "-byte blocks. The reader supports 2048-byte blocks only."};
    }
    // The primary tree comes first, also when a damaged disc has its descriptor after another one.
    std::stable_partition(descriptors.begin(), descriptors.end(),
                          [](const TreeDescriptor& d) { return d.tree.kind == IsoTreeKind::iso9660; });
    // Rock Ridge is a second set of names in the folders of the primary tree.
    if (!descriptors.empty() && descriptors.front().tree.kind == IsoTreeKind::iso9660) {
        const auto skip = find_rock_ridge(source, descriptors.front().root);
        if (!skip.ok()) {
            return skip.error();
        }
        if (skip.value()) {
            volume.susp_skip_ = *skip.value();
            auto rock_ridge = descriptors.front();
            rock_ridge.tree.kind = IsoTreeKind::rock_ridge;
            descriptors.insert(descriptors.begin() + 1, std::move(rock_ridge));
        }
    }
    if (descriptors.empty()) {
        return Error{ErrorCode::parse, "The root folder record is not valid."};
    }
    for (const auto& d : descriptors) {
        info.trees.push_back(d.tree);
    }
    const auto chosen = choose_tree(info.trees, options);
    if (!chosen.ok()) {
        return chosen.error();
    }
    info.tree = chosen.value();
    const auto& used = descriptors[info.tree];
    info.joliet = used.tree.kind == IsoTreeKind::joliet;
    info.joliet_level = used.tree.joliet_level;
    info.rock_ridge = used.tree.kind == IsoTreeKind::rock_ridge;
    if (used.bytes[0] != kPrimary) {
        // The Joliet identifiers keep the case and the characters that ISO 9660 cannot hold.
        read_identifiers(used.bytes, info.joliet, info);
    }
    volume.root_ = to_entry(used.root, false);
    volume.root_.name.clear();
    volume.root_.folder = true;
    return volume;
}

/// Reads the records of the folder, skips "." and "..", and joins the extents of multi-extent files.
Result<std::vector<Entry>> IsoVolume::list(const Entry& folder) {
    damaged_ = false;
    if (!folder.folder || folder.extents.empty()) {
        return Error{ErrorCode::invalid_argument, "The entry is not a folder."};
    }
    const Extent extent = folder.extents.front();
    const u64 bytes = std::min(extent.length, options_.limits.max_folder_bytes);
    if (bytes < extent.length) {
        damaged_ = true;
    }
    const u64 blocks = (bytes + kBlock - 1) / kBlock;
    if (extent.block >= source_->block_count() || blocks > source_->block_count() - extent.block) {
        return Error{ErrorCode::parse, "The folder is past the end of the source."};
    }
    std::vector<u8> data(static_cast<usize>(blocks) * kBlock);
    if (auto ok = source_->read(extent.block, static_cast<u32>(blocks), data); !ok.ok()) {
        return ok.error();
    }
    std::vector<Entry> entries;
    bool continues = false;  // The previous record had the multi-extent flag.
    usize pos = 0;
    while (pos < bytes) {
        const usize in_block = pos % kBlock;
        const u8 len = data[pos];
        if (len == 0) {
            // The rest of the block is padding: records do not cross a block edge.
            pos += kBlock - in_block;
            continue;
        }
        if (in_block + len > kBlock || pos + len > data.size()) {
            damaged_ = true;
            break;
        }
        const auto record = parse_record(std::span<const u8>(&data[pos], len));
        pos += len;
        if (!record) {
            damaged_ = true;
            break;
        }
        if (record->self_or_parent) {
            continue;
        }
        Entry entry = to_entry(*record, info_.joliet);
        if (info_.rock_ridge) {
            const auto area = std::span<const u8>(record->system_use);
            auto keep = apply_rock_ridge(area.subspan(std::min(susp_skip_, area.size())), entry);
            if (!keep.ok()) {
                damaged_ = true;  // The entry keeps its ISO 9660 name.
            } else if (!keep.value()) {
                continues = false;
                continue;
            }
        }
        if (continues && !entries.empty() && entries.back().name == entry.name) {
            entries.back().extents.push_back(entry.extents.front());
            entries.back().size += entry.size;
        } else {
            if (entries.size() >= options_.limits.max_entries) {
                damaged_ = true;
                break;
            }
            entries.push_back(std::move(entry));
        }
        continues = (record->flags & kMultiExtent) != 0;
    }
    return entries;
}

/// Reads the SUSP entries of an area and of its continuation areas (CE), at most 16 of them.
Result<bool> IsoVolume::apply_rock_ridge(std::span<const u8> system_use, Entry& entry) {
    constexpr int kMaxContinuations = 16;
    std::string name;
    bool has_name = false;
    std::string link;
    bool link_continues = false;  // The last link component goes on in the next component.
    bool keep = true;
    std::optional<u64> moved;  // CL: the block of a folder that Rock Ridge moved away.
    std::vector<u8> more;
    std::span<const u8> area = system_use;
    for (int hop = 0;; ++hop) {
        std::optional<std::array<u64, 3>> next;  // CE: block, offset and length.
        usize pos = 0;
        while (pos + 4 <= area.size()) {
            const u8* e = &area[pos];
            const usize len = e[2];
            if (len < 4 || pos + len > area.size()) {
                break;
            }
            const char a = static_cast<char>(e[0]);
            const char b = static_cast<char>(e[1]);
            if (a == 'S' && b == 'T') {
                break;
            }
            if (a == 'C' && b == 'E' && len >= 28) {
                next = std::array<u64, 3>{le32(e + 4), le32(e + 12), le32(e + 20)};
            } else if (a == 'N' && b == 'M' && len >= 5 && (e[4] & 0x06U) == 0) {
                name.append(reinterpret_cast<const char*>(e + 5), len - 5);
                has_name = true;
            } else if (a == 'P' && b == 'X' && len >= 12) {
                entry.mode = le32(e + 4);
            } else if (a == 'S' && b == 'L' && len >= 5) {
                for (usize q = 5; q + 2 <= len;) {
                    const u8 flags = e[q];
                    const usize n = e[q + 1];
                    if (q + 2 + n > len) {
                        break;
                    }
                    std::string part;
                    if ((flags & 0x08U) != 0) {
                        // The root: "/" at the start, and an empty component ("a//b") in the middle.
                        link += '/';
                    } else {
                        part = (flags & 0x02U) != 0   ? std::string(".")
                               : (flags & 0x04U) != 0 ? std::string("..")
                                                      : std::string(reinterpret_cast<const char*>(e + q + 2), n);
                        if (!link.empty() && !link_continues && link != "/") {
                            link += '/';
                        }
                        link += part;
                    }
                    link_continues = (flags & 0x01U) != 0;
                    q += 2 + n;
                }
            } else if (a == 'T' && b == 'F' && len >= 5) {
                // The dates follow in the order of the flag bits: creation (bit 0), modification (bit 1), ...
                const u8 flags = e[4];
                const usize size = (flags & 0x80U) != 0 ? 17 : 7;
                const usize at = 5 + ((flags & 0x01U) != 0 ? size : 0);
                if ((flags & 0x02U) != 0 && at + size <= len) {
                    entry.modified = size == 17 ? parse_volume_date(std::span<const u8, 17>(e + at, 17))
                                                : parse_record_date(std::span<const u8, 7>(e + at, 7));
                }
            } else if (a == 'C' && b == 'L' && len >= 12) {
                moved = le32(e + 4);
            } else if (a == 'R' && b == 'E') {
                keep = false;
            }
            pos += len;
        }
        if (!next || hop + 1 >= kMaxContinuations) {
            break;
        }
        const auto [block, offset, length] = *next;
        if (offset >= kBlock || length > kBlock - offset || block >= source_->block_count()) {
            return Error{ErrorCode::parse, "A Rock Ridge continuation area is outside the volume."};
        }
        more.assign(static_cast<usize>(length), 0);
        if (auto ok = source_->read_bytes(block * kBlock + offset, more); !ok.ok()) {
            return ok.error();
        }
        area = more;
    }
    if (has_name && !name.empty()) {
        entry.name = std::move(name);
    }
    if (!link.empty()) {
        entry.link = std::move(link);
    }
    if (moved) {
        // The moved folder: its "." record gives the size of its records.
        if (*moved >= source_->block_count()) {
            return Error{ErrorCode::parse, "A moved Rock Ridge folder is outside the volume."};
        }
        std::array<u8, kBlock> first{};
        if (auto ok = source_->read(*moved, 1, first); !ok.ok()) {
            return ok.error();
        }
        const auto self = parse_record(std::span<const u8>(first.data(), first.size()));
        if (!self) {
            return Error{ErrorCode::parse, "A moved Rock Ridge folder has no \".\" record."};
        }
        entry.folder = true;
        entry.size = self->length;
        entry.extents = {{*moved, self->length}};
    }
    return keep;
}

/// Finds the extent that holds the offset, then reads from each extent until out is full or the file ends.
Result<usize> IsoVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    usize done = 0;
    u64 base = 0;  // The file offset of the start of the extent.
    for (const auto& extent : file.extents) {
        if (done == out.size()) {
            break;
        }
        const u64 end = base + extent.length;
        const u64 at = offset + done;
        if (at < end) {
            const u64 inner = at - base;
            const auto n = static_cast<usize>(std::min<u64>(out.size() - done, extent.length - inner));
            if (auto ok = source_->read_bytes(extent.block * kBlock + inner, out.subspan(done, n)); !ok.ok()) {
                return ok.error();
            }
            done += n;
        }
        base = end;
    }
    return done;
}

/// Gives the depth limit of the read limits.
int IsoVolume::max_depth() const noexcept {
    return options_.limits.max_depth;
}

/// Gives WalkOrder::folder_first.
WalkOrder IsoVolume::walk_order() const noexcept {
    return WalkOrder::folder_first;
}

/// Opens only a folder that walk() can read.
bool IsoVolume::can_open(const Entry& entry) const noexcept {
    return entry.folder && !entry.extents.empty();
}

/// Gives the key that stops walk() from opening the same folder two times.
std::optional<u64> IsoVolume::folder_key(const Entry& entry) const noexcept {
    if (entry.extents.empty()) {
        return std::nullopt;
    }
    return entry.extents.front().block;
}

}  // namespace dc::fs
