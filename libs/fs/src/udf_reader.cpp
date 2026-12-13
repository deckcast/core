// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The UDF reader, from ECMA-167 3rd edition (parts 3 and 4) and the OSTA UDF specification. The offsets of the
// descriptor fields are the offsets of these documents.

#include <deckcast/fs/udf_reader.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The tag identifiers of ECMA-167.
enum Tag : u16 {
    kPrimaryVolume = 1,
    kAnchor = 2,
    kPartition = 5,
    kLogicalVolume = 6,
    kTerminating = 8,
    kFileSet = 256,
    kFileIdentifier = 257,
    kAllocationExtent = 258,
    kFileEntry = 261,
    kExtendedFileEntry = 266,
};

/// The deepest chain of allocation extent descriptors that the reader follows.
constexpr int kMaxAdChain = 1024;

/// Reads a 16-bit little-endian value.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Reads a 32-bit little-endian value.
u32 le32(const u8* p) noexcept {
    return u32{le16(p)} | (u32{le16(p + 2)} << 16U);
}

/// Reads a 64-bit little-endian value.
u64 le64(const u8* p) noexcept {
    return u64{le32(p)} | (u64{le32(p + 4)} << 32U);
}

/// Tells if a descriptor tag has the identifier and a good checksum (the sum of bytes 0 to 3 and 5 to 15).
bool tag_is(std::span<const u8> d, u16 id) noexcept {
    if (d.size() < 16 || le16(d.data()) != id) {
        return false;
    }
    u8 sum = 0;
    for (usize i = 0; i < 16; ++i) {
        if (i != 4) {
            sum = static_cast<u8>(sum + d[i]);
        }
    }
    return sum == d[4];
}

/// Puts a code point in UTF-8.
void put_utf8(std::string& out, u32 c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6U));
        out += static_cast<char>(0x80 | (c & 0x3FU));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12U));
        out += static_cast<char>(0x80 | ((c >> 6U) & 0x3FU));
        out += static_cast<char>(0x80 | (c & 0x3FU));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18U));
        out += static_cast<char>(0x80 | ((c >> 12U) & 0x3FU));
        out += static_cast<char>(0x80 | ((c >> 6U) & 0x3FU));
        out += static_cast<char>(0x80 | (c & 0x3FU));
    }
}

/// Gives the text of a dstring field: the last byte is the length of the CS0 string at the start.
std::string dstring(std::span<const u8> field) {
    if (field.empty()) {
        return {};
    }
    const usize n = std::min<usize>(field.back(), field.size() - 1);
    return udf_cs0_to_utf8(field.first(n));
}

/// Gives a date of a UDF timestamp (ECMA-167 1/7.3): the time zone in the low 12 bits of the first field.
DateTime timestamp(const u8* p) {
    DateTime d;
    const u16 type_zone = le16(p);
    d.year = static_cast<s16>(le16(p + 2));
    d.month = p[4];
    d.day = p[5];
    d.hour = p[6];
    d.minute = p[7];
    d.second = p[8];
    s32 zone = static_cast<s32>(type_zone & 0x0FFFU);
    if (zone >= 0x800) {
        zone -= 0x1000;
    }
    d.utc_offset_min = zone == -2047 ? 0 : zone;
    if (d.year == 0 || d.month < 1 || d.month > 12 || d.day < 1 || d.day > 31) {
        return {};
    }
    return d;
}

}  // namespace

/// Keeps the source and the limits.
UdfVolume::UdfVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

/// Adds the start of a physical partition, or finds the block in the extents of the metadata file.
Result<u64> UdfVolume::block_of(u16 partition, u64 lbn) const {
    if (partition >= maps_.size()) {
        return fail(ErrorCode::parse, "A UDF address names a partition that the volume does not have");
    }
    const Map& m = maps_[partition];
    if (!m.metadata) {
        if (lbn >= m.length) {
            return fail(ErrorCode::parse, "A UDF address is after the end of its partition");
        }
        return m.start + lbn;
    }
    u64 base = 0;
    for (const auto& e : m.metadata_extents) {
        const u64 blocks = e.length / info_.block_size;
        if (lbn < base + blocks) {
            return e.block + (lbn - base);
        }
        base += blocks;
    }
    return fail(ErrorCode::parse, "A UDF address is after the end of the metadata partition");
}

/// Maps the block, then reads it from the source.
Result<std::vector<u8>> UdfVolume::read_block(u16 partition, u64 lbn) const {
    auto block = block_of(partition, lbn);
    if (!block.ok()) {
        return block.error();
    }
    std::vector<u8> out(info_.block_size);
    if (auto r = source_->read(block.value(), 1, out); !r.ok()) {
        return r.error();
    }
    return out;
}

/// Reads short (type 0) or long (type 1) allocation descriptors. An extent of type 3 continues the list in an
/// allocation extent descriptor. The extents end at the information length.
Result<void> UdfVolume::read_extents(std::span<const u8> ads, int type, u16 partition, u64 size, Entry& entry,
                                     int depth) const {
    const usize step = type == 0 ? 8 : 16;
    u64 have = 0;
    for (const auto& e : entry.extents) {
        have += e.length;
    }
    for (usize at = 0; at + step <= ads.size() && have < size; at += step) {
        const u8* ad = ads.data() + at;
        const u32 raw = le32(ad);
        const u32 length = raw & 0x3FFFFFFFU;
        const u32 kind = raw >> 30U;
        if (length == 0) {
            break;
        }
        const u64 lbn = le32(ad + 4);
        const u16 part = type == 0 ? partition : le16(ad + 8);
        if (kind == 3) {
            if (depth >= kMaxAdChain) {
                return fail(ErrorCode::parse, "The UDF allocation descriptors form a loop");
            }
            auto next = read_block(part, lbn);
            if (!next.ok()) {
                return next.error();
            }
            const auto& b = next.value();
            if (!tag_is(b, kAllocationExtent)) {
                return fail(ErrorCode::parse, "A UDF allocation extent descriptor is damaged");
            }
            const u32 l_ad = std::min<u32>(le32(&b[20]), static_cast<u32>(b.size() - 24));
            return read_extents(std::span<const u8>(b).subspan(24, l_ad), type, part, size, entry, depth + 1);
        }
        const u64 used = std::min<u64>(length, size - have);
        if (kind == 0) {
            auto block = block_of(part, lbn);
            if (!block.ok()) {
                return block.error();
            }
            // Blocks that follow in the partition follow on the source: one extent covers the run.
            entry.extents.push_back({block.value(), used});
        } else {
            entry.extents.push_back({kUnrecordedBlock, used});
        }
        have += used;
    }
    return {};
}

/// Reads a file entry or an extended file entry, and makes the Entry with its size, date and data.
Result<Entry> UdfVolume::read_entry(u16 partition, u64 lbn, std::string name, bool folder) const {
    auto read = read_block(partition, lbn);
    if (!read.ok()) {
        return read.error();
    }
    const auto& b = read.value();
    const bool extended = tag_is(b, kExtendedFileEntry);
    if (!extended && !tag_is(b, kFileEntry)) {
        return fail(ErrorCode::parse, "The UDF file entry of \"" + name + "\" is damaged");
    }
    Entry e;
    e.name = std::move(name);
    e.folder = folder;
    e.size = le64(&b[56]);
    e.modified = timestamp(&b[extended ? 92 : 84]);
    const usize ea_at = extended ? 216 : 176;
    const u32 l_ea = le32(&b[extended ? 208 : 168]);
    const u32 l_ad = le32(&b[extended ? 212 : 172]);
    if (ea_at + u64{l_ea} + l_ad > b.size()) {
        return fail(ErrorCode::parse, "The UDF file entry of \"" + e.name + "\" is longer than a block");
    }
    const auto ads = std::span<const u8>(b).subspan(ea_at + l_ea, l_ad);
    const int type = le16(&b[34]) & 0x7;
    if (type == 3) {
        e.data.assign(ads.begin(), ads.begin() + static_cast<std::ptrdiff_t>(std::min<u64>(ads.size(), e.size)));
        e.size = e.data.size();
        return e;
    }
    if (type != 0 && type != 1) {
        return fail(ErrorCode::unsupported, "The UDF file entry of \"" + e.name + "\" uses extended descriptors");
    }
    if (auto r = read_extents(ads, type, partition, e.size, e, 0); !r.ok()) {
        return r.error();
    }
    return e;
}

/// Reads the folder data and its file identifier descriptors.
Result<std::vector<Entry>> UdfVolume::list(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, "\"" + folder.name + "\" is not a folder");
    }
    if (folder.size > limits_.max_folder_bytes) {
        return fail(ErrorCode::parse, "The UDF folder \"" + folder.name + "\" is too large");
    }
    std::vector<u8> data(static_cast<usize>(folder.size));
    auto got = read(folder, 0, data);
    if (!got.ok()) {
        return got.error();
    }
    data.resize(got.value());
    std::vector<Entry> out;
    usize at = 0;
    while (at + 38 <= data.size()) {
        const auto fid = std::span<const u8>(data).subspan(at);
        if (!tag_is(fid, kFileIdentifier)) {
            return fail(ErrorCode::parse, "A UDF file identifier in \"" + folder.name + "\" is damaged");
        }
        const u8 flags = fid[18];
        const u8 l_fi = fid[19];
        const u16 l_iu = le16(&fid[36]);
        const usize length = (38 + usize{l_iu} + l_fi + 3) & ~usize{3};
        if (38 + usize{l_iu} + l_fi > fid.size()) {
            return fail(ErrorCode::parse, "A UDF file identifier in \"" + folder.name + "\" is cut");
        }
        at += length;
        // Bit 2 marks a deleted entry and bit 3 the parent folder.
        if ((flags & 0x0CU) != 0) {
            continue;
        }
        if (out.size() >= limits_.max_entries) {
            return fail(ErrorCode::parse, "The UDF folder \"" + folder.name + "\" has too many entries");
        }
        std::string name = udf_cs0_to_utf8(fid.subspan(38 + l_iu, l_fi));
        auto entry = read_entry(le16(&fid[28]), le32(&fid[24]), std::move(name), (flags & 0x02U) != 0);
        if (!entry.ok()) {
            return entry.error();
        }
        // Bit 0 hides the entry from the user.
        entry.value().hidden = (flags & 0x01U) != 0;
        out.push_back(std::move(entry).value());
    }
    return out;
}

/// Lists the folders on the path one by one.
Result<Entry> UdfVolume::find(std::string_view path) {
    Entry current = root_;
    while (!path.empty()) {
        if (path.front() == '/') {
            path.remove_prefix(1);
            continue;
        }
        const auto slash = path.find('/');
        const std::string_view name = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash);
        auto entries = list(current);
        if (!entries.ok()) {
            return entries.error();
        }
        const auto found = std::find_if(entries.value().begin(), entries.value().end(),
                                        [name](const Entry& e) { return e.name == name; });
        if (found == entries.value().end()) {
            return fail(ErrorCode::not_found, "UDF has no \"" + std::string(name) + "\"");
        }
        current = *found;
    }
    return current;
}

/// Copies embedded data, reads recorded extents, and gives zeros for unrecorded ones.
Result<usize> UdfVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (!file.data.empty() || file.extents.empty()) {
        if (offset >= file.data.size()) {
            return usize{0};
        }
        const auto n = static_cast<usize>(std::min<u64>(out.size(), file.data.size() - offset));
        std::copy_n(file.data.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
        return n;
    }
    usize done = 0;
    u64 base = 0;
    for (const auto& extent : file.extents) {
        if (done == out.size()) {
            break;
        }
        const u64 end = base + extent.length;
        const u64 at = offset + done;
        if (at < end) {
            const u64 inner = at - base;
            const auto n = static_cast<usize>(std::min<u64>(out.size() - done, extent.length - inner));
            if (extent.block == kUnrecordedBlock) {
                std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(done), n, u8{0});
            } else if (auto ok = source_->read_bytes(extent.block * info_.block_size + inner, out.subspan(done, n));
                       !ok.ok()) {
                return ok.error();
            }
            done += n;
        }
        base = end;
    }
    return done;
}

/// Walks with a stack of folders. A set of folder blocks stops loops.
Result<void> UdfVolume::walk(const std::function<bool(const std::string&, const Entry&)>& visit) {
    struct Pending {
        std::string path;
        Entry folder;
        int depth;
    };
    std::vector<Pending> stack{{"", root_, 0}};
    std::set<u64> seen;
    while (!stack.empty()) {
        Pending p = std::move(stack.back());
        stack.pop_back();
        auto entries = list(p.folder);
        if (!entries.ok()) {
            return entries.error();
        }
        std::vector<Pending> next;
        for (const auto& e : entries.value()) {
            const std::string path = p.path + "/" + e.name;
            if (!visit(path, e)) {
                return {};
            }
            const u64 key = e.extents.empty() ? kUnrecordedBlock : e.extents.front().block;
            if (e.folder && p.depth + 1 < limits_.max_depth && (key == kUnrecordedBlock || seen.insert(key).second)) {
                next.push_back({path, e, p.depth + 1});
            }
        }
        for (auto it = next.rbegin(); it != next.rend(); ++it) {
            stack.push_back(std::move(*it));
        }
    }
    return {};
}

/// Finds the anchor, reads the volume descriptors, the partition maps, the metadata file, the file set and the root.
Result<UdfVolume> open_udf(BlockSource& source, const ReadLimits& limits) {
    UdfVolume v(source, limits);
    const u32 bs = source.block_size();
    v.info_.block_size = bs;
    std::vector<u8> b(bs);
    // The anchor: block 256, the last block, or 256 blocks before the last block.
    bool anchored = false;
    const u64 last = source.block_count() == 0 ? 0 : source.block_count() - 1;
    for (const u64 at : {u64{256}, last, last >= 256 ? last - 256 : u64{0}}) {
        if (at < source.block_count() && source.read(at, 1, b).ok() && tag_is(b, kAnchor)) {
            anchored = true;
            break;
        }
    }
    if (!anchored) {
        return fail(ErrorCode::parse, "The source has no UDF anchor");
    }
    const std::array<std::pair<u64, u64>, 2> sequences{std::pair<u64, u64>{le32(&b[20]), le32(&b[16]) / bs},
                                                       std::pair<u64, u64>{le32(&b[28]), le32(&b[24]) / bs}};

    struct Partition {
        u16 number;
        u64 start;
        u64 length;
    };
    std::vector<Partition> partitions;
    std::vector<u8> lvd;
    for (const auto& [first, count] : sequences) {
        partitions.clear();
        lvd.clear();
        for (u64 i = 0; i < std::min<u64>(count, 256); ++i) {
            if (!source.read(first + i, 1, b).ok()) {
                break;
            }
            const u16 id = le16(b.data());
            if (!tag_is(b, id) || id == kTerminating) {
                break;
            }
            if (id == kPrimaryVolume) {
                v.info_.volume_set = dstring(std::span<const u8>(b).subspan(72, 128));
                v.info_.recorded = timestamp(&b[376]);
            } else if (id == kPartition) {
                partitions.push_back({le16(&b[22]), le32(&b[188]), le32(&b[192])});
            } else if (id == kLogicalVolume) {
                lvd = b;
            }
        }
        if (!lvd.empty() && !partitions.empty()) {
            break;
        }
    }
    if (lvd.empty() || partitions.empty()) {
        return fail(ErrorCode::parse, "The UDF volume has no logical volume or no partition");
    }
    if (le32(&lvd[212]) != bs) {
        return fail(ErrorCode::unsupported, "The UDF block size is not the block size of the source");
    }
    v.info_.label = dstring(std::span<const u8>(lvd).subspan(84, 128));
    // The domain identifier "*OSTA UDF Compliant" keeps the revision in its suffix.
    v.info_.revision = le16(&lvd[216 + 24]);
    const auto physical = [&partitions](u16 number) -> const Partition* {
        for (const auto& p : partitions) {
            if (p.number == number) {
                return &p;
            }
        }
        return nullptr;
    };
    const u32 map_bytes = le32(&lvd[264]);
    const u32 map_count = le32(&lvd[268]);
    usize at = 440;
    std::vector<std::pair<usize, u32>> metadata_files;  // The map index and the metadata file location.
    for (u32 i = 0; i < map_count; ++i) {
        if (at + 2 > lvd.size() || at + 2 > 440 + u64{map_bytes}) {
            return fail(ErrorCode::parse, "The UDF partition maps are cut");
        }
        const u8 type = lvd[at];
        const u8 length = lvd[at + 1];
        if (length < 6 || at + length > lvd.size()) {
            return fail(ErrorCode::parse, "A UDF partition map is damaged");
        }
        UdfVolume::Map m;
        if (type == 1) {
            const auto* p = physical(le16(&lvd[at + 4]));
            if (p == nullptr) {
                return fail(ErrorCode::parse, "A UDF partition map names a partition that the volume does not have");
            }
            m.start = p->start;
            m.length = p->length;
        } else if (type == 2 && length >= 64) {
            const std::string_view ident(reinterpret_cast<const char*>(&lvd[at + 5]), 23);
            if (ident.substr(0, 22) != "*UDF Metadata Partitio") {
                return fail(ErrorCode::unsupported, "The UDF volume uses a sparable or virtual partition");
            }
            const auto* p = physical(le16(&lvd[at + 38]));
            if (p == nullptr) {
                return fail(ErrorCode::parse, "The UDF metadata partition names a partition that is not there");
            }
            m.metadata = true;
            m.start = p->start;
            m.length = p->length;
            metadata_files.emplace_back(v.maps_.size(), le32(&lvd[at + 40]));
            v.info_.metadata = true;
        } else {
            return fail(ErrorCode::unsupported, "The UDF volume has a partition map of an unknown type");
        }
        v.maps_.push_back(std::move(m));
        at += length;
    }
    // The metadata file is a file entry in the physical partition; its extents are the metadata partition.
    for (const auto& [index, location] : metadata_files) {
        UdfVolume::Map physical_map = v.maps_[index];
        physical_map.metadata = false;
        UdfVolume reader(source, limits);
        reader.info_ = v.info_;
        reader.maps_ = {physical_map};
        auto file = reader.read_entry(0, location, "metadata", false);
        if (!file.ok()) {
            return file.error();
        }
        v.maps_[index].metadata_extents = file.value().extents;
    }
    // The file set descriptor, then the root folder.
    const u32 fsd_lbn = le32(&lvd[252]);
    const u16 fsd_part = le16(&lvd[256]);
    auto fsd = v.read_block(fsd_part, fsd_lbn);
    if (!fsd.ok()) {
        return fsd.error();
    }
    if (!tag_is(fsd.value(), kFileSet)) {
        return fail(ErrorCode::parse, "The UDF file set descriptor is damaged");
    }
    auto root = v.read_entry(le16(&fsd.value()[408]), le32(&fsd.value()[404]), "", true);
    if (!root.ok()) {
        return root.error();
    }
    v.root_ = std::move(root).value();
    return v;
}

/// Looks for the NSR descriptor of the volume recognition sequence.
bool has_udf(BlockSource& source) {
    if (source.block_size() != 2048) {
        return false;
    }
    std::vector<u8> b(2048);
    for (u64 block = 16; block < 32 && block < source.block_count(); ++block) {
        if (!source.read(block, 1, b).ok()) {
            return false;
        }
        const std::string_view id(reinterpret_cast<const char*>(&b[1]), 5);
        if (id == "NSR02" || id == "NSR03") {
            return true;
        }
    }
    return false;
}

/// Reads 8-bit characters as Latin-1 and 16-bit characters as big-endian UTF-16.
std::string udf_cs0_to_utf8(std::span<const u8> bytes) {
    std::string out;
    if (bytes.empty()) {
        return out;
    }
    if (bytes[0] == 8) {
        for (usize i = 1; i < bytes.size(); ++i) {
            put_utf8(out, bytes[i]);
        }
    } else if (bytes[0] == 16) {
        for (usize i = 1; i + 1 < bytes.size(); i += 2) {
            u32 c = (u32{bytes[i]} << 8U) | bytes[i + 1];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes.size()) {
                const u32 low = (u32{bytes[i + 2]} << 8U) | bytes[i + 3];
                if (low >= 0xDC00 && low < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10U) + (low - 0xDC00);
                    i += 2;
                }
            }
            put_utf8(out, c);
        }
    }
    return out;
}

}  // namespace dc::fs
