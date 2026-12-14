// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The HFS+ reader, from Apple Technical Note TN1150 "HFS Plus Volume Format". The section names in the comments are
// the names of TN1150.

#include "deckcast/fs/hfsplus.hpp"

#include <deckcast/fs/hfs.hpp>
#include <deckcast/fs/partition.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace dc::fs {

namespace {

/// The signature of an HFS+ volume header: "H+".
constexpr u16 kHfsPlusSignature = 0x482B;
/// The signature of an HFSX volume header: "HX".
constexpr u16 kHfsxSignature = 0x4858;
/// The signature of an HFS master directory block: "BD".
constexpr u16 kHfsSignature = 0x4244;
/// The byte offset of the volume header (and of the HFS master directory block) in a volume.
constexpr u64 kHeaderOffset = 1024;
/// The catalog node ID of the parent of the root folder.
constexpr u32 kRootParentId = 1;
/// The catalog node ID of the root folder.
constexpr u32 kRootFolderId = 2;
/// The catalog node ID of the extents overflow file.
constexpr u32 kExtentsFileId = 3;
/// The catalog node ID of the catalog file.
constexpr u32 kCatalogFileId = 4;
/// The catalog record types.
constexpr u16 kFolderRecord = 1;
/// A file record.
constexpr u16 kFileRecord = 2;
/// A folder thread record.
constexpr u16 kFolderThread = 3;
/// A file thread record.
constexpr u16 kFileThread = 4;
/// The bytes of a folder record and of a file record.
constexpr usize kFolderRecordBytes = 88;
/// The bytes of a file record.
constexpr usize kFileRecordBytes = 248;
/// The B-tree node kinds.
constexpr s8 kLeafNode = -1;
/// An index node.
constexpr s8 kIndexNode = 0;
/// The header node.
constexpr s8 kHeaderNode = 1;
/// The B-tree attribute of keys with a 16-bit length (kBTBigKeysMask).
constexpr u32 kBigKeys = 0x2;
/// The B-tree attribute of index keys of their own length (kBTVariableIndexKeysMask).
constexpr u32 kVariableIndexKeys = 0x4;
/// The key compare type of HFSX with binary order (kHFSBinaryCompare).
constexpr u8 kBinaryCompare = 0xBC;
/// The volume attribute of a journaled volume (kHFSVolumeJournaledBit).
constexpr u32 kJournaled = u32{1} << 13;
/// The Finder flag of an invisible file or folder.
constexpr u16 kInvisible = 0x4000;
/// The BSD owner flag of a file that macOS compressed (UF_COMPRESSED).
constexpr u8 kCompressedFlag = 0x20;
/// The file type bits and the symbolic link type of a POSIX mode.
constexpr u16 kModeTypeMask = 0xF000;
/// A symbolic link.
constexpr u16 kModeLink = 0xA000;
/// The longest symbolic link target that the reader reads.
constexpr u64 kMaxLinkBytes = 4096;
/// The seconds from 1904-01-01 (the HFS+ epoch) to 1970-01-01.
constexpr s64 kEpochTo1970 = 2082844800;
/// The B-tree nodes that the reader keeps in memory.
constexpr usize kNodeCacheSize = 4096;
/// The name of the private folder of file hard links: four NUL characters, then "HFS+ Private Data".
constexpr std::u16string_view kPrivateFiles{u"\0\0\0\0HFS+ Private Data", 21};
/// The name of the private folder of folder hard links.
constexpr std::u16string_view kPrivateFolders = u".HFS+ Private Directory Data\r";

/// Reads a big-endian 16-bit value.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8) | p[1]);
}

/// Reads a big-endian 32-bit value.
u32 be32(const u8* p) noexcept {
    return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | u32{p[3]};
}

/// Reads a big-endian 64-bit value.
u64 be64(const u8* p) noexcept {
    return (u64{be32(p)} << 32) | be32(p + 4);
}

/// Gives the date of an HFS+ time: seconds since 1904-01-01 00:00. 0 gives no date.
DateTime hfs_time(u32 seconds) {
    DateTime out;
    if (seconds == 0) {
        return out;
    }
    const s64 unix_seconds = static_cast<s64>(seconds) - kEpochTo1970;
    s64 days = unix_seconds / 86400;
    s64 rest = unix_seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    // The civil date of a day number (days from 1970-01-01), from the proleptic Gregorian calendar.
    days += 719468;
    const s64 era = (days >= 0 ? days : days - 146096) / 146097;
    const s64 doe = days - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    out.year = static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0));
    out.month = static_cast<int>(month);
    out.day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    out.hour = static_cast<int>(rest / 3600);
    out.minute = static_cast<int>(rest / 60 % 60);
    out.second = static_cast<int>(rest % 60);
    return out;
}

/// Gives the UTF-16 units of an HFSUniStr255 (a 16-bit length, then big-endian UTF-16 units). The span must hold it.
std::u16string uni_name(std::span<const u8> bytes) {
    std::u16string out;
    if (bytes.size() < 2) {
        return out;
    }
    const usize length = std::min<usize>(be16(bytes.data()), (bytes.size() - 2) / 2);
    out.reserve(length);
    for (usize i = 0; i < length; ++i) {
        out.push_back(static_cast<char16_t>(be16(bytes.data() + 2 + 2 * i)));
    }
    return out;
}

/// Gives the UTF-8 text of UTF-16 units. A "/" becomes ":" and a bad surrogate becomes U+FFFD.
std::string utf8_name(std::u16string_view name) {
    std::string out;
    out.reserve(name.size());
    for (usize i = 0; i < name.size(); ++i) {
        u32 cp = name[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < name.size() && name[i + 1] >= 0xDC00 && name[i + 1] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<u32>(name[i + 1]) - 0xDC00);
            ++i;
        } else if (cp >= 0xD800 && cp < 0xE000) {
            cp = 0xFFFD;
        }
        if (cp == '/') {
            cp = ':';
        }
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

/// Reads an HFSPlusForkData record (80 bytes): the logical size, the blocks and the first eight extents.
HfsPlusVolume::Fork parse_fork(const u8* p, u32 file_id, bool resource) {
    HfsPlusVolume::Fork fork;
    fork.size = be64(p);
    fork.blocks = be32(p + 12);
    fork.file_id = file_id;
    fork.resource = resource;
    u64 have = 0;
    for (usize i = 0; i < 8; ++i) {
        const u32 start = be32(p + 16 + i * 8);
        const u32 count = be32(p + 20 + i * 8);
        if (count == 0) {
            break;
        }
        fork.runs.push_back({start, count});
        have += count;
    }
    fork.complete = have >= fork.blocks;
    return fork;
}

/// The catalog key of a record: the parent folder and the name.
struct CatalogKey {
    u32 parent{0};             ///< The catalog node ID of the parent folder (or of the item, for a thread record).
    std::span<const u8> name;  ///< The HFSUniStr255 of the name.
};

/// Reads a catalog key (HFSPlusCatalogKey). It gives nothing for a key that is too short.
std::optional<CatalogKey> catalog_key(std::span<const u8> key) {
    if (key.size() < 8) {
        return std::nullopt;
    }
    return CatalogKey{be32(key.data() + 2), key.subspan(6)};
}

/// Tells if the name of a catalog key is empty (a thread record).
bool empty_name(const CatalogKey& key) {
    return key.name.size() < 2 || be16(key.name.data()) == 0;
}

/// Gives the volume header and the facts of where it is, at a byte offset of the source: an HFS+ volume there, or an
/// HFS wrapper with an HFS+ volume inside.
struct Found {
    u64 offset{0};                 ///< The byte offset of the HFS+ volume.
    bool wrapped{false};           ///< The volume is in an HFS wrapper.
    std::array<u8, 512> header{};  ///< The volume header.
};

/// Looks for an HFS+ volume at a byte offset of the source: its header, or an HFS wrapper that holds one.
std::optional<Found> probe(BlockSource& source, u64 base) {
    const u64 size = source.block_count() * source.block_size();
    if (size < base + kHeaderOffset + 512) {
        return std::nullopt;
    }
    Found found;
    if (!source.read_bytes(base + kHeaderOffset, found.header).ok()) {
        return std::nullopt;
    }
    const u16 signature = be16(found.header.data());
    if (signature == kHfsPlusSignature || signature == kHfsxSignature) {
        found.offset = base;
        return found;
    }
    if (signature != kHfsSignature || be16(found.header.data() + 124) != kHfsPlusSignature) {
        return std::nullopt;
    }
    // The HFS wrapper (TN1150 "HFS Wrapper"): the embedded volume starts at drAlBlSt (in 512-byte sectors) plus the
    // first allocation block of drEmbedExtent.
    const u32 block = be32(found.header.data() + 20);
    const u64 first = u64{be16(found.header.data() + 28)} * 512;
    const u64 start = be16(found.header.data() + 126);
    auto inner = probe(source, base + first + start * block);
    if (!inner || inner->wrapped) {
        return std::nullopt;
    }
    inner->wrapped = true;
    return inner;
}

/// Finds the HFS+ volume of a source: at the start, or in a partition.
std::optional<Found> find_volume(BlockSource& source) {
    if (auto here = probe(source, 0)) {
        return here;
    }
    auto table = read_partitions(source);
    if (!table.ok()) {
        return std::nullopt;
    }
    for (const auto& p : table.value().partitions) {
        if (auto inside = probe(source, p.offset)) {
            return inside;
        }
    }
    return std::nullopt;
}

/// Splits a path at "/". Empty parts and "." are left out.
std::vector<std::string> split(std::string_view path) {
    std::vector<std::string> parts;
    usize at = 0;
    while (at <= path.size()) {
        const usize end = std::min(path.find('/', at), path.size());
        const auto part = path.substr(at, end - at);
        if (!part.empty() && part != ".") {
            parts.emplace_back(part);
        }
        at = end + 1;
    }
    return parts;
}

/// Gives the decimal digits of a number as UTF-16 units, for the names "iNode123" and "dir_45".
std::u16string decimal(u32 value) {
    std::u16string digits;
    for (const char c : std::to_string(value)) {
        digits.push_back(static_cast<char16_t>(c));
    }
    return digits;
}

}  // namespace

/// Keeps the source and the limits.
HfsPlusVolume::HfsPlusVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

/// Looks up the extents overflow file from the end of the runs that the fork has, until it has all its blocks.
Result<void> HfsPlusVolume::complete_fork(Fork& fork) {
    if (fork.complete) {
        return {};
    }
    if (fork.file_id == kExtentsFileId) {
        return fail(ErrorCode::parse, "The HFS+ extents overflow file has more than eight extents");
    }
    u64 have = 0;
    for (const Run& r : fork.runs) {
        have += r.count;
    }
    const u8 type = fork.resource ? 0xFF : 0x00;
    const u32 id = fork.file_id;
    for (int guard = 0; have < fork.blocks && guard < 1'000'000; ++guard) {
        const u64 target = have;
        bool added = false;
        /// The extent key (HFSPlusExtentKey): forkType at 2, fileID at 4, startBlock at 8.
        const auto order = [](std::span<const u8> key) {
            return std::tuple{be32(key.data() + 4), key[2], be32(key.data() + 8)};
        };
        auto scanned = scan(
            extents_,
            [&](std::span<const u8> key) {
                return key.size() >= 12 && order(key) <= std::tuple{id, type, static_cast<u32>(target)};
            },
            [&](std::span<const u8> key, std::span<const u8> data) {
                if (key.size() < 12 || data.size() < 64) {
                    return true;
                }
                const auto k = order(key);
                if (k < std::tuple{id, type, static_cast<u32>(target)}) {
                    return true;
                }
                if (k == std::tuple{id, type, static_cast<u32>(target)}) {
                    for (usize i = 0; i < 8; ++i) {
                        const u32 count = be32(data.data() + 4 + i * 8);
                        if (count == 0) {
                            break;
                        }
                        fork.runs.push_back({be32(data.data() + i * 8), count});
                        have += count;
                    }
                    added = true;
                }
                return false;
            });
        if (!scanned.ok()) {
            return scanned.error();
        }
        if (!added) {
            return fail(ErrorCode::parse, "The HFS+ extents overflow file has no extents of a fork");
        }
    }
    fork.complete = true;
    return {};
}

/// Maps the byte range to the allocation blocks of the runs and reads it from the source.
Result<usize> HfsPlusVolume::read_fork(Fork& fork, u64 offset, std::span<u8> out) {
    if (offset >= fork.size || out.empty()) {
        return usize{0};
    }
    if (auto ok = complete_fork(fork); !ok.ok()) {
        return ok.error();
    }
    const u64 want = std::min<u64>(out.size(), fork.size - offset);
    const u64 block = info_.block_size;
    u64 done = 0;
    u64 run_start = 0;  // The byte offset in the fork of the current run.
    for (const Run& r : fork.runs) {
        const u64 run_bytes = u64{r.count} * block;
        if (offset + done < run_start + run_bytes) {
            const u64 in_run = offset + done - run_start;
            const u64 n = std::min(want - done, run_bytes - in_run);
            const u64 at = info_.offset + u64{r.start} * block + in_run;
            if (auto ok = source_->read_bytes(at, out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
                !ok.ok()) {
                return ok.error();
            }
            done += n;
            if (done == want) {
                break;
            }
        }
        run_start += run_bytes;
    }
    if (done < want) {
        return fail(ErrorCode::parse, "An HFS+ fork is larger than its extents");
    }
    return static_cast<usize>(done);
}

/// Reads the node from the fork of the tree, through a cache.
Result<std::shared_ptr<const std::vector<u8>>> HfsPlusVolume::read_node(Tree& tree, u32 node) {
    if (node >= tree.nodes) {
        return fail(ErrorCode::parse, "An HFS+ B-tree link points outside the tree");
    }
    const u64 key = (u64{&tree == &catalog_ ? 1U : 2U} << 32) | node;
    if (const auto it = node_cache_.find(key); it != node_cache_.end()) {
        return it->second;
    }
    auto bytes = std::make_shared<std::vector<u8>>(tree.node_size);
    auto n = read_fork(tree.fork, u64{node} * tree.node_size, *bytes);
    if (!n.ok()) {
        return n.error();
    }
    if (n.value() != tree.node_size) {
        return fail(ErrorCode::parse, "An HFS+ B-tree node is outside its file");
    }
    if (node_cache_.size() >= kNodeCacheSize) {
        node_cache_.clear();
    }
    node_cache_.emplace(key, bytes);
    return std::shared_ptr<const std::vector<u8>>(std::move(bytes));
}

/// Goes down the index nodes to the last key that is not after the search key, then follows the leaf records and the
/// forward links of the leaf nodes.
Result<void> HfsPlusVolume::scan(Tree& tree, const std::function<bool(std::span<const u8> key)>& not_after,
                                 const std::function<bool(std::span<const u8> key, std::span<const u8> data)>& visit) {
    if (tree.root == 0) {
        return {};
    }
    /// Gives record i of a node as its key and its data, or nothing when the offsets are damaged.
    const auto record = [&tree](const std::vector<u8>& n, u16 count,
                                u16 i) -> std::optional<std::pair<std::span<const u8>, std::span<const u8>>> {
        const usize size = tree.node_size;
        const usize start = be16(n.data() + size - 2 * (usize{i} + 1));
        const usize end = be16(n.data() + size - 2 * (usize{i} + 2));
        if (i >= count || start < 14 || end <= start || end > size - 2 * (usize{count} + 1) || end - start < 2) {
            return std::nullopt;
        }
        const std::span<const u8> rec(n.data() + start, end - start);
        const usize key_bytes = usize{be16(rec.data())} + 2;
        if (key_bytes > rec.size()) {
            return std::nullopt;
        }
        return std::pair{rec.first(key_bytes), rec.subspan(key_bytes)};
    };
    u32 node = tree.root;
    for (u32 level = 0;; ++level) {
        if (level > tree.depth + 1 || level > 32) {
            return fail(ErrorCode::parse, "The HFS+ B-tree is deeper than its header says");
        }
        auto read = read_node(tree, node);
        if (!read.ok()) {
            return read.error();
        }
        const auto& n = *read.value();
        const auto kind = static_cast<s8>(n[8]);
        const u16 count = be16(n.data() + 10);
        if (kind == kLeafNode) {
            break;
        }
        if (kind != kIndexNode || count == 0) {
            return fail(ErrorCode::parse, "The HFS+ B-tree has a damaged index node");
        }
        std::optional<u32> child;
        for (u16 i = 0; i < count; ++i) {
            const auto r = record(n, count, i);
            if (!r) {
                return fail(ErrorCode::parse, "The HFS+ B-tree has a damaged index record");
            }
            if (i > 0 && !not_after(r->first)) {
                break;
            }
            // The child pointer follows the key: of its own length, or of the largest key length.
            const usize key_bytes = tree.variable_index_keys ? r->first.size() : usize{tree.max_key} + 2;
            const usize full = r->first.size() + r->second.size();
            if (key_bytes + 4 > full) {
                return fail(ErrorCode::parse, "The HFS+ B-tree has a damaged index record");
            }
            const u8* base = r->first.data();
            child = be32(base + key_bytes);
        }
        node = *child;
    }
    for (u32 visited = 0; node != 0; ++visited) {
        if (visited > tree.nodes) {
            return fail(ErrorCode::parse, "The HFS+ B-tree leaf nodes make a loop");
        }
        auto read = read_node(tree, node);
        if (!read.ok()) {
            return read.error();
        }
        const auto& n = *read.value();
        if (static_cast<s8>(n[8]) != kLeafNode) {
            return fail(ErrorCode::parse, "The HFS+ B-tree has a damaged leaf chain");
        }
        const u16 count = be16(n.data() + 10);
        for (u16 i = 0; i < count; ++i) {
            const auto r = record(n, count, i);
            if (!r) {
                return fail(ErrorCode::parse, "The HFS+ B-tree has a damaged leaf record");
            }
            if (!visit(r->first, r->second)) {
                return {};
            }
        }
        node = be32(n.data());
    }
    return {};
}

/// Decodes a folder or a file record, with the target of a hard link or a folder hard link and the text of a
/// symbolic link.
Result<std::pair<Entry, HfsPlusVolume::Node>> HfsPlusVolume::decode(std::span<const u8> key, std::span<const u8> data) {
    const auto k = catalog_key(key);
    if (!k || data.size() < 2) {
        return fail(ErrorCode::parse, "The HFS+ catalog has a damaged record");
    }
    const u16 type = be16(data.data());
    Entry e;
    Node node;
    e.name = utf8_name(uni_name(k->name));
    const u8* d = data.data();
    if (type == kFolderRecord) {
        if (data.size() < kFolderRecordBytes) {
            return fail(ErrorCode::parse, "The HFS+ catalog has a short folder record");
        }
        e.folder = true;
        e.id = be32(d + 8);
        e.modified = hfs_time(be32(d + 16));
        e.mode = be16(d + 42);
        node.mac.finder_flags = be16(d + 56);
        e.hidden = (node.mac.finder_flags & kInvisible) != 0;
        node.folder_id = be32(d + 8);
        return std::pair{std::move(e), std::move(node)};
    }
    if (type != kFileRecord || data.size() < kFileRecordBytes) {
        return fail(ErrorCode::parse, "The HFS+ catalog has a damaged file record");
    }
    const u32 id = be32(d + 8);
    e.id = id;
    e.modified = hfs_time(be32(d + 16));
    e.mode = be16(d + 42);
    node.mac.type = mac_roman_to_utf8(std::span<const u8>(d + 48, 4));
    node.mac.creator = mac_roman_to_utf8(std::span<const u8>(d + 52, 4));
    node.mac.finder_flags = be16(d + 56);
    node.mac.compressed = (d[41] & kCompressedFlag) != 0;
    e.hidden = (node.mac.finder_flags & kInvisible) != 0;
    node.data = parse_fork(d + 88, id, false);
    node.resource = parse_fork(d + 168, id, true);
    const u32 special = be32(d + 44);
    if (std::memcmp(d + 48, "hlnk", 4) == 0 && std::memcmp(d + 52, "hfs+", 4) == 0 && private_files_ != 0) {
        // A file hard link (TN1150 "Hard Links"): the data is in the node "iNode<special>" of the private folder.
        auto target = child(private_files_, u"iNode" + decimal(special));
        if (target.ok()) {
            const Node& t = target.value().second;
            node.data = t.data;
            node.resource = t.resource;
            node.mac.type = t.mac.type;
            node.mac.creator = t.mac.creator;
            node.mac.compressed = t.mac.compressed;
            node.mac.hard_link = true;
            e.mode = target.value().first.mode;
            e.modified = target.value().first.modified;
        }
    } else if (std::memcmp(d + 48, "fdrp", 4) == 0 && std::memcmp(d + 52, "MACS", 4) == 0 && private_folders_ != 0) {
        // A folder hard link: the folder is "dir_<special>" in the private folder of folder links.
        auto target = child(private_folders_, u"dir_" + decimal(special));
        if (target.ok() && target.value().first.folder) {
            e.folder = true;
            e.mode = target.value().first.mode;
            node.folder_id = target.value().second.folder_id;
            node.mac.hard_link = true;
            return std::pair{std::move(e), std::move(node)};
        }
    }
    node.mac.resource_size = node.resource.size;
    e.size = node.mac.compressed ? 0 : node.data.size;
    if ((e.mode & kModeTypeMask) == kModeLink && node.data.size <= kMaxLinkBytes) {
        std::string target(static_cast<usize>(node.data.size), '\0');
        auto n = read_fork(node.data, 0, std::span<u8>(reinterpret_cast<u8*>(target.data()), target.size()));
        if (n.ok()) {
            target.resize(n.value());
            e.link = std::move(target);
        }
    }
    return std::pair{std::move(e), std::move(node)};
}

/// Scans the records of the folder for the name.
Result<std::pair<Entry, HfsPlusVolume::Node>> HfsPlusVolume::child(u32 folder, const std::u16string& name) {
    std::optional<Result<std::pair<Entry, Node>>> found;
    auto scanned = scan(
        catalog_,
        [folder](std::span<const u8> key) {
            const auto k = catalog_key(key);
            return k && (k->parent < folder || (k->parent == folder && empty_name(*k)));
        },
        [&](std::span<const u8> key, std::span<const u8> data) {
            const auto k = catalog_key(key);
            if (!k || k->parent < folder) {
                return true;
            }
            if (k->parent > folder) {
                return false;
            }
            if (uni_name(k->name) != name) {
                return true;
            }
            found = decode(key, data);
            return false;
        });
    if (!scanned.ok()) {
        return scanned.error();
    }
    if (!found) {
        return fail(ErrorCode::not_found, "The HFS+ folder has no entry of this name");
    }
    return std::move(*found);
}

/// Scans the records whose key has the folder as parent. The thread record of the folder comes first and is skipped.
Result<std::vector<Entry>> HfsPlusVolume::list_id(u32 folder) {
    std::vector<Entry> out;
    std::optional<Error> failed;
    auto scanned = scan(
        catalog_,
        [folder](std::span<const u8> key) {
            const auto k = catalog_key(key);
            return k && (k->parent < folder || (k->parent == folder && empty_name(*k)));
        },
        [&](std::span<const u8> key, std::span<const u8> data) {
            const auto k = catalog_key(key);
            if (!k || k->parent < folder) {
                return true;
            }
            if (k->parent > folder) {
                return false;
            }
            if (data.size() < 2) {
                return true;
            }
            const u16 type = be16(data.data());
            if (type == kFolderThread || type == kFileThread) {
                return true;
            }
            auto decoded = decode(key, data);
            if (!decoded.ok()) {
                failed = decoded.error();
                return false;
            }
            auto& [entry, node] = decoded.value();
            const bool private_folder = entry.folder && node.folder_id != 0 &&
                                        (node.folder_id == private_files_ || node.folder_id == private_folders_) &&
                                        !node.mac.hard_link;
            if (!private_folder) {
                if (out.size() >= limits_.max_entries) {
                    failed = fail(ErrorCode::parse, "The HFS+ folder has too many entries");
                    return false;
                }
                nodes_[entry.id] = std::move(node);
                out.push_back(std::move(entry));
            }
            return true;
        });
    if (!scanned.ok()) {
        return scanned.error();
    }
    if (failed) {
        return *failed;
    }
    return out;
}

/// Looks the entry up in the facts that list() kept; an entry from elsewhere is found through its thread record.
Result<HfsPlusVolume::Node*> HfsPlusVolume::node_of(const Entry& entry) {
    if (const auto it = nodes_.find(entry.id); it != nodes_.end()) {
        return &it->second;
    }
    if (entry.id > 0xFFFFFFFFULL) {
        return fail(ErrorCode::not_found, "The entry is not on this HFS+ volume");
    }
    // The thread record (key: the ID and an empty name) gives the parent; a list of the parent fills nodes_.
    const auto id = static_cast<u32>(entry.id);
    std::optional<u32> parent;
    auto scanned = scan(
        catalog_,
        [id](std::span<const u8> key) {
            const auto k = catalog_key(key);
            return k && (k->parent < id || (k->parent == id && empty_name(*k)));
        },
        [&](std::span<const u8> key, std::span<const u8> data) {
            const auto k = catalog_key(key);
            if (k && k->parent == id && empty_name(*k) && data.size() >= 8) {
                parent = be32(data.data() + 4);
            }
            return false;
        });
    if (!scanned.ok()) {
        return scanned.error();
    }
    if (!parent) {
        return fail(ErrorCode::not_found, "The HFS+ catalog has no thread record of the entry");
    }
    if (auto listed = list_id(*parent); !listed.ok()) {
        return listed.error();
    }
    if (const auto it = nodes_.find(entry.id); it != nodes_.end()) {
        return &it->second;
    }
    return fail(ErrorCode::not_found, "The entry is not on this HFS+ volume");
}

/// Lists the folder that the entry names: the folder itself, or the target of a folder hard link.
Result<std::vector<Entry>> HfsPlusVolume::list(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, folder.name + " is a file, not a folder");
    }
    if (folder.id == kRootFolderId) {
        return list_id(kRootFolderId);
    }
    auto node = node_of(folder);
    if (!node.ok()) {
        return node.error();
    }
    return list_id(node.value()->folder_id);
}

/// Lists each folder of the path and matches the names.
Result<Entry> HfsPlusVolume::find(std::string_view path) {
    Entry at = root_;
    for (const auto& part : split(path)) {
        if (!at.folder) {
            return fail(ErrorCode::not_found, std::string(path) + " is not on the volume");
        }
        auto items = list(at);
        if (!items.ok()) {
            return items.error();
        }
        const auto it = std::find_if(items.value().begin(), items.value().end(),
                                     [&part](const Entry& e) { return e.name == part; });
        if (it == items.value().end()) {
            return fail(ErrorCode::not_found, std::string(path) + " is not on the volume");
        }
        at = *it;
    }
    return at;
}

/// Reads the data fork. A compressed file has its data in an attribute that TN1150 does not describe.
Result<usize> HfsPlusVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, file.name + " is a folder");
    }
    auto node = node_of(file);
    if (!node.ok()) {
        return node.error();
    }
    if (node.value()->mac.compressed) {
        return fail(ErrorCode::unsupported,
                    file.name + " is compressed by macOS (decmpfs), which this reader cannot read");
    }
    return read_fork(node.value()->data, offset, out);
}

/// Reads the resource fork.
Result<usize> HfsPlusVolume::read_resource(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, file.name + " is a folder");
    }
    auto node = node_of(file);
    if (!node.ok()) {
        return node.error();
    }
    return read_fork(node.value()->resource, offset, out);
}

/// Gives the Finder facts that list() kept.
Result<HfsPlusFile> HfsPlusVolume::file_info(const Entry& file) {
    auto node = node_of(file);
    if (!node.ok()) {
        return node.error();
    }
    return node.value()->mac;
}

/// Lists the folders depth first, to the depth of the limits.
Result<void> HfsPlusVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) {
    struct Item {
        Entry entry;
        std::string path;
        int depth;
    };
    std::vector<Item> stack{{root_, "", 0}};
    while (!stack.empty()) {
        Item item = std::move(stack.back());
        stack.pop_back();
        if (item.depth >= limits_.max_depth) {
            return fail(ErrorCode::parse, "The HFS+ volume has folders that are too deep");
        }
        auto items = list(item.entry);
        if (!items.ok()) {
            return items.error();
        }
        for (auto it = items.value().rbegin(); it != items.value().rend(); ++it) {
            const std::string path = item.path + "/" + it->name;
            if (it->folder) {
                stack.push_back({*it, path, item.depth + 1});
            }
        }
        // The visits come in the order of the folder, before the subfolders that the stack holds.
        for (const auto& e : items.value()) {
            if (!visit(item.path + "/" + e.name, e)) {
                return {};
            }
        }
    }
    return {};
}

/// Finds the volume, reads the volume header, opens the two B-trees, finds the private folders and the label.
Result<HfsPlusVolume> open_hfsplus(BlockSource& source, const ReadLimits& limits) {
    const auto found = find_volume(source);
    if (!found) {
        return fail(ErrorCode::parse, "The source has no HFS+ volume");
    }
    const u8* h = found->header.data();
    const u16 signature = be16(h);
    const u16 version = be16(h + 2);
    if ((signature == kHfsPlusSignature && version != 4) || (signature == kHfsxSignature && version != 5)) {
        return fail(ErrorCode::parse, "The HFS+ volume header has an unknown version");
    }
    HfsPlusVolume v(source, limits);
    auto& info = v.info_;
    info.offset = found->offset;
    info.wrapped = found->wrapped;
    info.hfsx = signature == kHfsxSignature;
    info.journaled = (be32(h + 4) & kJournaled) != 0;
    info.created = hfs_time(be32(h + 16));
    info.modified = hfs_time(be32(h + 20));
    info.files = be32(h + 32);
    info.folders = be32(h + 36);
    info.block_size = be32(h + 40);
    info.blocks = be32(h + 44);
    info.free_blocks = be32(h + 48);
    if (info.block_size < 512 || (info.block_size & (info.block_size - 1)) != 0) {
        return fail(ErrorCode::parse, "The HFS+ volume header has an invalid block size");
    }
    v.extents_.fork = parse_fork(h + 192, kExtentsFileId, false);
    v.catalog_.fork = parse_fork(h + 272, kCatalogFileId, false);
    // The header node of each B-tree (TN1150 "Header Record"): the node descriptor, then the header record.
    for (auto* tree : {&v.extents_, &v.catalog_}) {
        std::array<u8, 106> head{};
        auto n = v.read_fork(tree->fork, 0, head);
        if (!n.ok()) {
            return n.error();
        }
        if (n.value() != head.size() || static_cast<s8>(head[8]) != kHeaderNode) {
            return fail(ErrorCode::parse, "An HFS+ B-tree has no header node");
        }
        const u8* r = head.data() + 14;
        tree->depth = be16(r);
        tree->root = be32(r + 2);
        tree->node_size = be16(r + 18);
        tree->max_key = be16(r + 20);
        tree->nodes = be32(r + 22);
        const u32 attributes = be32(r + 38);
        tree->variable_index_keys = (attributes & kVariableIndexKeys) != 0;
        if (tree->node_size < 512 || tree->node_size > 32768 || (tree->node_size & (tree->node_size - 1)) != 0 ||
            (attributes & kBigKeys) == 0) {
            return fail(ErrorCode::parse, "An HFS+ B-tree has an invalid header record");
        }
        if (tree == &v.catalog_) {
            info.case_sensitive = info.hfsx && r[37] == kBinaryCompare;
        }
    }
    // The label is the name in the thread record of the root folder.
    auto scanned = v.scan(
        v.catalog_,
        [](std::span<const u8> key) {
            const auto k = catalog_key(key);
            return k && (k->parent < kRootFolderId || (k->parent == kRootFolderId && empty_name(*k)));
        },
        [&info](std::span<const u8> key, std::span<const u8> data) {
            const auto k = catalog_key(key);
            if (!k || k->parent < kRootFolderId) {
                return true;
            }
            if (k->parent == kRootFolderId && empty_name(*k) && data.size() >= 10 &&
                be16(data.data()) == kFolderThread && be32(data.data() + 4) == kRootParentId) {
                info.label = utf8_name(uni_name(data.subspan(8)));
            }
            return false;
        });
    if (!scanned.ok()) {
        return scanned.error();
    }
    // The private folders of hard links, when the volume has them.
    if (auto files = v.child(kRootFolderId, std::u16string(kPrivateFiles)); files.ok()) {
        v.private_files_ = files.value().second.folder_id;
    }
    if (auto folders = v.child(kRootFolderId, std::u16string(kPrivateFolders)); folders.ok()) {
        v.private_folders_ = folders.value().second.folder_id;
    }
    v.root_.folder = true;
    v.root_.id = kRootFolderId;
    v.root_.modified = info.modified;
    return v;
}

/// Looks for the volume header, as open_hfsplus() does.
bool has_hfsplus(BlockSource& source) {
    return find_volume(source).has_value();
}

}  // namespace dc::fs
