// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/hfs.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The signature of the master directory block of an HFS volume: "BD".
constexpr u16 kHfsSignature = 0x4244;
/// The signature of an embedded HFS+ volume in an HFS wrapper: "H+".
constexpr u16 kEmbeddedHfsPlus = 0x482B;
/// The signature of the driver descriptor map (block 0) of an Apple partition map: "ER".
constexpr u16 kDriverMap = 0x4552;
/// The signature of an Apple partition map entry: "PM".
constexpr u16 kPartitionEntry = 0x504D;
/// The byte offset of the master directory block in an HFS volume.
constexpr u64 kMdbOffset = 1024;
/// The catalog node ID of the parent of the root folder.
constexpr u32 kRootParent = 1;
/// The catalog node ID of the root folder.
constexpr u32 kRootId = 2;
/// The file ID of the extents overflow file.
constexpr u32 kExtentsFile = 3;
/// The file ID of the catalog file.
constexpr u32 kCatalogFile = 4;
/// The largest catalog or extents file that the reader loads.
constexpr u64 kMaxTreeBytes = u64{256} << 20;
/// The Finder flag of an invisible file or folder.
constexpr u16 kInvisible = 0x4000;
/// The seconds from 1904-01-01 (the HFS epoch) to 1970-01-01.
constexpr s64 kEpochTo1970 = 2082844800;

/// The Unicode code points of the Mac Roman bytes 0x80 to 0xFF.
constexpr std::array<u16, 128> kMacRoman{
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5,
    0x00E7, 0x00E9, 0x00E8, 0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4,
    0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC, 0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6,
    0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8, 0x221E, 0x00B1, 0x2264, 0x2265,
    0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8, 0x00BF,
    0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5,
    0x0152, 0x0153, 0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044,
    0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02, 0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1,
    0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4, 0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9,
    0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7};

/// Reads a big-endian 16-bit value.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8) | p[1]);
}

/// Reads a big-endian 32-bit value.
u32 be32(const u8* p) noexcept {
    return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | u32{p[3]};
}

/// Gives the date of an HFS time: seconds since 1904-01-01 00:00 (local time). 0 gives no date.
DateTime hfs_date(u32 seconds) {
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
    const s64 day = doy - (153 * mp + 2) / 5 + 1;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    out.year = static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0));
    out.month = static_cast<int>(month);
    out.day = static_cast<int>(day);
    out.hour = static_cast<int>(rest / 3600);
    out.minute = static_cast<int>(rest % 3600 / 60);
    out.second = static_cast<int>(rest % 60);
    return out;
}

/// The extents of a fork, in allocation blocks: the start and the count of each.
using BlockRuns = std::vector<std::pair<u32, u32>>;

/// Reads an extent record: three extents of a start block and a block count (16 bits each).
void add_extent_record(const u8* p, BlockRuns& runs) {
    for (int i = 0; i < 3; ++i) {
        const u16 start = be16(p + 4 * i);
        const u16 count = be16(p + 4 * i + 2);
        if (count != 0) {
            runs.emplace_back(start, count);
        }
    }
}

/// Gives the number of allocation blocks in runs.
u64 run_blocks(const BlockRuns& runs) {
    u64 n = 0;
    for (const auto& r : runs) {
        n += r.second;
    }
    return n;
}

/// The facts of an open volume that the parse needs: where the allocation blocks are.
struct Layout {
    u64 offset{0};      // The byte offset of the volume.
    u64 first{0};       // The byte offset of allocation block 0.
    u32 block_size{0};  // The allocation block size.
    u32 blocks{0};      // The allocation blocks.
};

/// Gives the byte extents of runs, cut to size bytes.
std::vector<Extent> byte_extents(const Layout& layout, const BlockRuns& runs, u64 size) {
    std::vector<Extent> out;
    u64 left = size;
    for (const auto& r : runs) {
        if (left == 0) {
            break;
        }
        const u64 bytes = std::min<u64>(u64{r.second} * layout.block_size, left);
        out.push_back(Extent{layout.first + u64{r.first} * layout.block_size, bytes});
        left -= bytes;
    }
    return out;
}

/// The records of the extents overflow file: the more extents of a fork after the first three.
using Overflow = std::map<std::pair<u8, u32>, std::map<u16, BlockRuns>>;

/// Gives the runs of a fork: the first three from its catalog record, then the overflow runs in order.
BlockRuns fork_runs(const u8* first, u8 fork, u32 id, const Overflow& overflow) {
    BlockRuns runs;
    add_extent_record(first, runs);
    if (const auto it = overflow.find({fork, id}); it != overflow.end()) {
        for (const auto& [start, more] : it->second) {
            runs.insert(runs.end(), more.begin(), more.end());
        }
    }
    return runs;
}

/// A B-tree file in memory, and the walk of its leaf nodes.
class Tree {
public:
    /// Keeps the bytes of the tree file.
    explicit Tree(std::vector<u8> bytes) : bytes_(std::move(bytes)) {}

    /// Reads the header node and visits each record of each leaf node, from the first leaf.
    Result<void> each_leaf_record(const std::function<Result<void>(std::span<const u8>)>& visit) const {
        if (bytes_.size() < 512) {
            return fail(ErrorCode::parse, "The HFS B-tree file is too small");
        }
        const u8* header = bytes_.data() + 14;
        const u16 node_size = be16(header + 18);
        if (node_size < 512 || node_size > 32768 || (node_size & (node_size - 1)) != 0) {
            return fail(ErrorCode::parse, "The HFS B-tree has an invalid node size");
        }
        const u64 nodes = bytes_.size() / node_size;
        u32 node = be32(header + 10);  // The first leaf node.
        std::set<u32> seen;
        while (node != 0) {
            if (node >= nodes || !seen.insert(node).second) {
                return fail(ErrorCode::parse, "The HFS B-tree has a broken leaf chain");
            }
            const u8* n = bytes_.data() + usize{node} * node_size;
            if (static_cast<s8>(n[8]) != -1) {
                return fail(ErrorCode::parse, "The HFS B-tree leaf chain points to a node that is not a leaf");
            }
            const u16 count = be16(n + 10);
            if (2 * (usize{count} + 1) + 14 > node_size) {
                return fail(ErrorCode::parse, "An HFS B-tree node has too many records");
            }
            for (u16 i = 0; i < count; ++i) {
                const usize at = node_size - 2 * (usize{i} + 1);
                const usize next = node_size - 2 * (usize{i} + 2);
                // The offset after the last record is the start of the free space.
                const u16 start = be16(n + at);
                const u16 end = be16(n + next);
                if (start < 14 || end <= start || end > node_size - 2 * (usize{count} + 1)) {
                    return fail(ErrorCode::parse, "The HFS B-tree has an invalid record offset");
                }
                if (auto r = visit(std::span<const u8>(n + start, end - start)); !r.ok()) {
                    return r;
                }
            }
            node = be32(n);
        }
        return {};
    }

private:
    std::vector<u8> bytes_;
};

/// Reads the source blocks that hold the bytes and copies the bytes.
Result<void> read_source(BlockSource& source, u64 offset, std::span<u8> out) {
    const u32 bs = source.block_size();
    if (out.empty()) {
        return {};
    }
    const u64 first = offset / bs;
    const u64 last = (offset + out.size() - 1) / bs;
    if (last >= source.block_count()) {
        return fail(ErrorCode::parse, "An HFS read is outside the source");
    }
    // Read in runs of at most 64 KiB, so that a large file does not need a large buffer.
    const u64 per_run = std::max<u64>(1, (u64{64} << 10) / bs);
    std::vector<u8> buffer;
    usize done = 0;
    for (u64 b = first; b <= last; b += per_run) {
        const u64 n = std::min(per_run, last - b + 1);
        buffer.resize(static_cast<usize>(n * bs));
        if (auto r = source.read(b, static_cast<u32>(n), buffer); !r.ok()) {
            return r;
        }
        const u64 skip = b == first ? offset % bs : 0;
        const usize take = std::min<usize>(out.size() - done, static_cast<usize>(n * bs - skip));
        std::copy_n(buffer.begin() + static_cast<std::ptrdiff_t>(skip), take,
                    out.begin() + static_cast<std::ptrdiff_t>(done));
        done += take;
    }
    return {};
}

/// Finds the byte offset of the HFS volume: 0 when byte 1024 has the signature, else the first "Apple_HFS"
/// partition of an Apple partition map.
Result<u64> find_volume(BlockSource& source) {
    auto read = [&source](u64 offset, std::span<u8> out) { return read_source(source, offset, out); };
    std::array<u8, 512> b{};
    if (auto r = read(kMdbOffset, b); r.ok() && be16(b.data()) == kHfsSignature) {
        return u64{0};
    }
    if (auto r = read(0, b); !r.ok() || be16(b.data()) != kDriverMap) {
        return fail(ErrorCode::parse, "No HFS volume and no Apple partition map");
    }
    const u32 block = be16(b.data() + 2) == 0 ? 512 : be16(b.data() + 2);
    const u64 size = source.block_count() * source.block_size();
    // The entries follow the driver descriptor map, one in each 512-byte block (or each block of the map block
    // size); the partition start counts blocks of the map block size (or 512 bytes).
    for (const u32 stride : {512u, block}) {
        for (u32 i = 1; i < 64; ++i) {
            if (!read(u64{i} * stride, b).ok() || be16(b.data()) != kPartitionEntry) {
                break;
            }
            const std::string type(reinterpret_cast<const char*>(b.data() + 48),
                                   strnlen(reinterpret_cast<const char*>(b.data() + 48), 32));
            if (type != "Apple_HFS") {
                continue;
            }
            for (const u32 unit : {block, 512u}) {
                const u64 offset = u64{be32(b.data() + 8)} * unit;
                std::array<u8, 512> mdb{};
                if (offset + kMdbOffset + 512 <= size && read(offset + kMdbOffset, mdb).ok() &&
                    be16(mdb.data()) == kHfsSignature) {
                    return offset;
                }
            }
        }
    }
    return fail(ErrorCode::parse, "The Apple partition map has no HFS partition");
}

}  // namespace

/// Maps the bytes 0x00 to 0x7F to ASCII and the others to their Unicode code points.
std::string mac_roman_to_utf8(std::span<const u8> bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (const u8 c : bytes) {
        const u32 cp = c < 0x80 ? c : kMacRoman[c - 0x80];
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

/// Keeps the source and the limits.
HfsVolume::HfsVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

/// Reads the bytes from the source.
Result<void> HfsVolume::read_bytes(u64 offset, std::span<u8> out) const {
    return read_source(*source_, offset, out);
}

/// Walks the extents up to the offset and reads from there.
Result<usize> HfsVolume::read_fork(const std::vector<Extent>& extents, u64 size, u64 offset, std::span<u8> out) const {
    if (offset >= size) {
        return usize{0};
    }
    const usize want = static_cast<usize>(std::min<u64>(out.size(), size - offset));
    usize done = 0;
    u64 at = 0;
    for (const auto& e : extents) {
        if (done == want) {
            break;
        }
        const u64 pos = offset + done;
        if (pos >= at + e.length) {
            at += e.length;
            continue;
        }
        const usize n = static_cast<usize>(std::min<u64>(want - done, at + e.length - pos));
        if (auto r = read_bytes(e.block + (pos - at), out.subspan(done, n)); !r.ok()) {
            return r.error();
        }
        done += n;
        at += e.length;
    }
    if (done < want) {
        return fail(ErrorCode::parse, "An HFS fork is shorter than its size");
    }
    return done;
}

/// Gives the record of the entry's catalog node ID.
Result<const HfsVolume::Record*> HfsVolume::record_of(const Entry& entry) const {
    const auto it = ids_.find(static_cast<u32>(entry.id));
    if (entry.id == 0 || it == ids_.end()) {
        return fail(ErrorCode::not_found, "The entry is not in this HFS volume");
    }
    return &records_[it->second];
}

/// Gives the entries whose parent is the folder, folders first, then by name.
Result<std::vector<Entry>> HfsVolume::list(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, folder.name + " is not a folder");
    }
    std::vector<Entry> out;
    const auto [begin, end] = children_.equal_range(static_cast<u32>(folder.id));
    for (auto it = begin; it != end; ++it) {
        if (out.size() >= limits_.max_entries) {
            return fail(ErrorCode::parse, "An HFS folder has too many entries");
        }
        out.push_back(records_[it->second].entry);
    }
    return out;
}

/// Goes down the path from the root, one name at a time.
Result<Entry> HfsVolume::find(std::string_view path) {
    Entry at = root_;
    usize pos = 0;
    while (pos < path.size()) {
        while (pos < path.size() && path[pos] == '/') {
            ++pos;
        }
        if (pos >= path.size()) {
            break;
        }
        const usize slash = path.find('/', pos);
        const std::string_view part = path.substr(pos, slash == std::string_view::npos ? path.npos : slash - pos);
        pos = slash == std::string_view::npos ? path.size() : slash;
        if (!at.folder) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the volume");
        }
        bool found = false;
        const auto [begin, end] = children_.equal_range(static_cast<u32>(at.id));
        for (auto it = begin; it != end; ++it) {
            if (records_[it->second].entry.name == part) {
                at = records_[it->second].entry;
                found = true;
                break;
            }
        }
        if (!found) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the volume");
        }
    }
    return at;
}

/// Reads the data fork from its byte extents.
Result<usize> HfsVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, file.name + " is a folder");
    }
    return read_fork(file.extents, file.size, offset, out);
}

/// Reads the resource fork from the extents of the record.
Result<usize> HfsVolume::read_resource(const Entry& file, u64 offset, std::span<u8> out) {
    auto record = record_of(file);
    if (!record.ok()) {
        return record.error();
    }
    return read_fork(record.value()->rsrc, record.value()->mac.resource_size, offset, out);
}

/// Gives the Finder facts of the record.
Result<HfsFile> HfsVolume::file_info(const Entry& file) const {
    auto record = record_of(file);
    if (!record.ok()) {
        return record.error();
    }
    return record.value()->mac;
}

/// Visits each folder once, to the depth limit.
Result<void> HfsVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) {
    bool stop = false;
    std::set<u32> seen;
    std::function<Result<void>(u32, const std::string&, int)> go = [&](u32 id, const std::string& base,
                                                                       int depth) -> Result<void> {
        if (depth > limits_.max_depth || !seen.insert(id).second) {
            return {};
        }
        const auto [begin, end] = children_.equal_range(id);
        for (auto it = begin; it != end && !stop; ++it) {
            const Entry& e = records_[it->second].entry;
            const std::string path = base + "/" + e.name;
            if (!visit(path, e)) {
                stop = true;
                break;
            }
            if (e.folder) {
                if (auto r = go(static_cast<u32>(e.id), path, depth + 1); !r.ok()) {
                    return r;
                }
            }
        }
        return {};
    };
    return go(kRootId, "", 0);
}

/// Reads the master directory block, the extents overflow file, then the whole catalog.
Result<HfsVolume> open_hfs(BlockSource& source, const ReadLimits& limits) {
    HfsVolume volume(source, limits);
    auto found = find_volume(source);
    if (!found.ok()) {
        return found.error();
    }
    std::array<u8, 162> mdb{};
    if (auto r = volume.read_bytes(found.value() + kMdbOffset, mdb); !r.ok()) {
        return r.error();
    }
    if (be16(mdb.data() + 124) == kEmbeddedHfsPlus) {
        return fail(ErrorCode::unsupported, "The HFS volume wraps an HFS+ volume, which Dub does not read yet");
    }
    Layout layout;
    layout.offset = found.value();
    layout.blocks = be16(mdb.data() + 18);
    layout.block_size = be32(mdb.data() + 20);
    layout.first = layout.offset + u64{be16(mdb.data() + 28)} * 512;
    if (layout.block_size == 0 || layout.block_size % 512 != 0 || layout.blocks == 0) {
        return fail(ErrorCode::parse, "The HFS master directory block has an invalid allocation block size");
    }
    auto& info = volume.info_;
    info.offset = layout.offset;
    info.block_size = layout.block_size;
    info.blocks = layout.blocks;
    info.created = hfs_date(be32(mdb.data() + 2));
    info.modified = hfs_date(be32(mdb.data() + 6));
    info.files = be32(mdb.data() + 84);
    info.folders = be32(mdb.data() + 88);
    const u8 label_size = std::min<u8>(mdb[36], 27);
    info.label = mac_roman_to_utf8(std::span<const u8>(mdb.data() + 37, label_size));

    // Loads a B-tree file from its runs and its size.
    auto load = [&](const BlockRuns& runs, u64 size) -> Result<std::vector<u8>> {
        if (size > kMaxTreeBytes || run_blocks(runs) * layout.block_size < size) {
            return fail(ErrorCode::parse, "An HFS B-tree file is too large or shorter than its size");
        }
        std::vector<u8> bytes(static_cast<usize>(size));
        auto n = volume.read_fork(byte_extents(layout, runs, size), size, 0, bytes);
        if (!n.ok()) {
            return n.error();
        }
        return bytes;
    };

    // The extents overflow file: the more extents of the forks with more than three.
    BlockRuns extents_runs;
    add_extent_record(mdb.data() + 134, extents_runs);
    auto extents_bytes = load(extents_runs, be32(mdb.data() + 130));
    if (!extents_bytes.ok()) {
        return extents_bytes.error();
    }
    Overflow overflow;
    if (!extents_bytes.value().empty()) {
        Tree tree(std::move(extents_bytes).value());
        auto r = tree.each_leaf_record([&overflow](std::span<const u8> rec) -> Result<void> {
            if (rec.size() < 8 + 12 || rec[0] < 7) {
                return fail(ErrorCode::parse, "An HFS extents record is too short");
            }
            const u8 fork = rec[1];
            const u32 id = be32(rec.data() + 2);
            const u16 start = be16(rec.data() + 6);
            const usize data = (usize{rec[0]} + 2) & ~usize{1};
            if (data + 12 > rec.size()) {
                return fail(ErrorCode::parse, "An HFS extents record is too short");
            }
            add_extent_record(rec.data() + data, overflow[{fork, id}][start]);
            return {};
        });
        if (!r.ok()) {
            return r.error();
        }
    }

    // The catalog.
    const BlockRuns catalog_runs = fork_runs(mdb.data() + 150, 0, kCatalogFile, overflow);
    auto catalog_bytes = load(catalog_runs, be32(mdb.data() + 146));
    if (!catalog_bytes.ok()) {
        return catalog_bytes.error();
    }
    Tree catalog(std::move(catalog_bytes).value());
    bool have_root = false;
    auto parsed = catalog.each_leaf_record([&](std::span<const u8> rec) -> Result<void> {
        if (rec.size() < 7 || rec[0] < 6 || usize{rec[0]} + 1 > rec.size()) {
            return fail(ErrorCode::parse, "An HFS catalog record is too short");
        }
        const u32 parent = be32(rec.data() + 2);
        const u8 name_size = std::min<u8>(rec[6], static_cast<u8>(rec[0] - 6));
        std::string name = mac_roman_to_utf8(rec.subspan(7, name_size));
        std::replace(name.begin(), name.end(), '/', ':');
        const usize at = (usize{rec[0]} + 2) & ~usize{1};
        if (at + 2 > rec.size()) {
            return fail(ErrorCode::parse, "An HFS catalog record has no data");
        }
        const u8* d = rec.data() + at;
        const usize left = rec.size() - at;
        HfsVolume::Record record;
        record.parent = parent;
        record.entry.name = std::move(name);
        if (d[0] == 1) {  // A folder.
            if (left < 70) {
                return fail(ErrorCode::parse, "An HFS folder record is too short");
            }
            record.id = be32(d + 6);
            record.entry.folder = true;
            record.entry.modified = hfs_date(be32(d + 14));
            record.entry.hidden = (be16(d + 30) & kInvisible) != 0;
        } else if (d[0] == 2) {  // A file.
            if (left < 102) {
                return fail(ErrorCode::parse, "An HFS file record is too short");
            }
            record.id = be32(d + 20);
            record.entry.size = be32(d + 26);
            record.entry.modified = hfs_date(be32(d + 48));
            record.entry.hidden = (be16(d + 12) & kInvisible) != 0;
            record.mac.type = mac_roman_to_utf8(std::span<const u8>(d + 4, 4));
            record.mac.creator = mac_roman_to_utf8(std::span<const u8>(d + 8, 4));
            record.mac.resource_size = be32(d + 36);
            const BlockRuns data = fork_runs(d + 74, 0x00, record.id, overflow);
            const BlockRuns rsrc = fork_runs(d + 86, 0xFF, record.id, overflow);
            if (run_blocks(data) * layout.block_size < record.entry.size ||
                run_blocks(rsrc) * layout.block_size < record.mac.resource_size) {
                return fail(ErrorCode::parse, "An HFS file is larger than its extents: " + record.entry.name);
            }
            record.entry.extents = byte_extents(layout, data, record.entry.size);
            record.rsrc = byte_extents(layout, rsrc, record.mac.resource_size);
        } else {
            return {};  // A thread record.
        }
        record.entry.id = record.id;
        if (volume.records_.size() >= limits.max_entries) {
            return fail(ErrorCode::parse, "The HFS catalog has too many records");
        }
        if (record.entry.folder && record.id == kRootId && parent == kRootParent) {
            volume.root_ = record.entry;
            have_root = true;
        }
        const usize index = volume.records_.size();
        volume.ids_[record.id] = index;
        volume.children_.emplace(parent, index);
        volume.records_.push_back(std::move(record));
        return {};
    });
    if (!parsed.ok()) {
        return parsed.error();
    }
    if (!have_root) {
        return fail(ErrorCode::parse, "The HFS catalog has no root folder");
    }
    // The catalog keeps the records of a folder in name order (Mac Roman, case-insensitive); list folders first.
    for (auto it = volume.children_.begin(); it != volume.children_.end();) {
        const u32 parent = it->first;
        const auto end = volume.children_.upper_bound(parent);
        std::vector<usize> order;
        for (auto i = it; i != end; ++i) {
            order.push_back(i->second);
        }
        std::stable_sort(order.begin(), order.end(), [&volume](usize a, usize b) {
            return volume.records_[a].entry.folder && !volume.records_[b].entry.folder;
        });
        auto i = it;
        for (const usize index : order) {
            (i++)->second = index;
        }
        it = end;
    }
    return volume;
}

/// Looks for the signature at byte 1024 or for an HFS partition.
bool has_hfs(BlockSource& source) {
    return find_volume(source).ok();
}

}  // namespace dc::fs
