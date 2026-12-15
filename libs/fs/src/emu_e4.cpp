// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/emu_e4.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace dc::fs {
namespace {

/// The bytes of one block.
constexpr u64 kBlock = 512;
/// The bytes of a folder or file entry.
constexpr usize kEntryBytes = 32;
/// The entries in one block.
constexpr usize kEntriesPerBlock = kBlock / kEntryBytes;
/// The blocks of the file table that a folder entry can name.
constexpr usize kFolderBlocks = 7;
/// The cluster map entry of the last cluster of a file.
constexpr u16 kLastCluster = 0x7FFF;
/// The highest block of the tables that the reader takes (the tables are at the start of the volume).
constexpr u32 kMaxTableBlock = 1U << 20U;

/// Reads a 16-bit little-endian value.
u16 le16(const u8* p) {
    return static_cast<u16>(p[0] | (u32{p[1]} << 8U));
}

/// Reads a 32-bit little-endian value.
u32 le32(const u8* p) {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// The fields of block 0.
struct Header {
    u32 blocks{0};
    u32 folder_start{0};
    u32 folder_blocks{0};
    u32 file_start{0};
    u32 file_blocks{0};
    u32 map_start{0};
    u32 map_blocks{0};
    u32 first_data{0};
    u32 clusters{0};
    u32 blocks_per_cluster{0};
};

/// Reads the fields of block 0 and checks their order: the tables come after block 0 and before the data, and the
/// cluster map has an entry for each cluster.
bool parse_header(std::span<const u8> b, Header& h) {
    if (b.size() < kBlock || std::memcmp(b.data(), "EMU3", 4) != 0) {
        return false;
    }
    h.blocks = le32(&b[4]);
    h.folder_start = le32(&b[8]);
    h.folder_blocks = le32(&b[12]);
    h.file_start = le32(&b[16]);
    h.file_blocks = le32(&b[20]);
    h.map_start = le32(&b[24]);
    h.map_blocks = le32(&b[28]);
    h.first_data = le32(&b[32]);
    h.clusters = le32(&b[36]);
    h.blocks_per_cluster = le32(&b[44]);
    /// Tells if a table of blocks is after block 0 and ends before the data.
    const auto table_ok = [&](u32 start, u32 count) {
        return start >= 1 && count >= 1 && u64{start} + count <= h.first_data;
    };
    return h.first_data <= kMaxTableBlock && table_ok(h.folder_start, h.folder_blocks) &&
           table_ok(h.file_start, h.file_blocks) && table_ok(h.map_start, h.map_blocks) && h.clusters >= 1 &&
           u64{h.map_blocks} * (kBlock / 2) > h.clusters && h.blocks_per_cluster >= 1 &&
           h.blocks_per_cluster <= (1U << 16U);
}

/// Gives the name of a 16-byte field: it ends at the first NUL, the spaces at the end are removed, and a byte that is
/// not printable ASCII becomes "_".
std::string entry_name(const u8* p) {
    std::string out;
    for (usize i = 0; i < 16 && p[i] != 0; ++i) {
        out.push_back(p[i] >= 0x20 && p[i] < 0x7F ? static_cast<char>(p[i]) : '_');
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Compares two names, ignoring the case of ASCII letters.
bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               /// Makes an ASCII letter small.
               const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
               return lower(x) == lower(y);
           });
}

/// Gives the extension of a file type: ".E4B" for a bank, else "." and the type.
std::string type_extension(const std::string& type) {
    if (type == "E4B0") {
        return ".E4B";
    }
    return type.empty() ? std::string() : "." + type;
}

}  // namespace

/// Reads the tables, then makes one folder for each used folder entry and one record for each used file entry.
Result<void> EmuE4Volume::read_tables(std::span<const u8> header) {
    Header h;
    if (!parse_header(header, h)) {
        return fail(ErrorCode::parse, "The source has no E-mu E4 volume");
    }
    info_.blocks = h.blocks;
    info_.first_data_block = h.first_data;
    info_.clusters = h.clusters;
    info_.blocks_per_cluster = h.blocks_per_cluster;
    const u64 cluster_bytes = u64{h.blocks_per_cluster} * kBlock;

    std::vector<u8> map(static_cast<usize>(h.map_blocks * kBlock));
    if (auto r = source_->read_bytes(h.map_start * kBlock, map); !r.ok()) {
        return r.error();
    }
    std::vector<u8> folders(static_cast<usize>(h.folder_blocks * kBlock));
    if (auto r = source_->read_bytes(h.folder_start * kBlock, folders); !r.ok()) {
        return r.error();
    }
    std::vector<u8> files(static_cast<usize>(h.file_blocks * kBlock));
    if (auto r = source_->read_bytes(h.file_start * kBlock, files); !r.ok()) {
        return r.error();
    }

    root_ = Entry{};
    root_.folder = true;
    for (usize f = 0; f * kEntryBytes < folders.size(); ++f) {
        const u8* fe = &folders[f * kEntryBytes];
        if (fe[0] == 0) {
            continue;
        }
        Folder folder;
        folder.entry.name = entry_name(fe);
        folder.entry.folder = true;
        folder.entry.id = folders_.size() + 1;
        for (usize k = 0; k < kFolderBlocks; ++k) {
            const u32 block = le16(fe + 18 + 2 * k);
            if (block == 0xFFFF || block < h.file_start || block >= h.file_start + h.file_blocks) {
                continue;
            }
            const u8* list = &files[(block - h.file_start) * kBlock];
            for (usize e = 0; e < kEntriesPerBlock; ++e) {
                const u8* p = list + e * kEntryBytes;
                if (p[0] == 0) {
                    continue;
                }
                Record rec;
                rec.file.raw_name = entry_name(p);
                rec.file.first_cluster = le16(p + 18);
                rec.file.clusters = le16(p + 20);
                const u32 last_blocks = le16(p + 22);
                const u32 last_bytes = le16(p + 24);
                for (usize i = 28; i < 32 && p[i] >= 0x20 && p[i] < 0x7F; ++i) {
                    rec.file.type.push_back(static_cast<char>(p[i]));
                }
                // A damaged entry is left out: a size outside its clusters, or a chain that leaves the map.
                if (rec.file.clusters == 0 || last_blocks == 0 || last_blocks > h.blocks_per_cluster ||
                    last_bytes > kBlock) {
                    continue;
                }
                rec.entry.size = (rec.file.clusters - 1) * cluster_bytes + (last_blocks - 1) * kBlock + last_bytes;
                u32 cluster = rec.file.first_cluster;
                bool ok = true;
                for (u32 n = 0; n < rec.file.clusters && ok; ++n) {
                    if (cluster == 0 || cluster >= h.clusters) {
                        ok = false;
                        break;
                    }
                    const u64 at = (h.first_data + u64{cluster - 1} * h.blocks_per_cluster) * kBlock;
                    if (!rec.entry.extents.empty() &&
                        rec.entry.extents.back().block + rec.entry.extents.back().length == at) {
                        rec.entry.extents.back().length += cluster_bytes;
                    } else {
                        rec.entry.extents.push_back({at, cluster_bytes});
                    }
                    const u16 next = le16(&map[usize{cluster} * 2]);
                    if (n + 1 < rec.file.clusters && next == kLastCluster) {
                        ok = false;
                    }
                    cluster = next;
                }
                if (!ok) {
                    continue;
                }
                // The last extent ends at the end of the file.
                u64 total = 0;
                for (const auto& x : rec.entry.extents) {
                    total += x.length;
                }
                rec.entry.extents.back().length -= total - rec.entry.size;
                rec.entry.name = rec.file.raw_name.empty() ? std::string("_") : rec.file.raw_name;
                rec.entry.name += type_extension(rec.file.type);
                rec.entry.id = (u64{1} << 32U) + records_.size();
                folder.files.push_back(records_.size());
                records_.push_back(std::move(rec));
            }
        }
        folder.entry.size = folder.files.size();
        folders_.push_back(std::move(folder));
    }
    info_.folders = folders_.size();
    info_.files = records_.size();
    return {};
}

/// Lists the folders for the root, or the records of a folder.
Result<std::vector<Entry>> EmuE4Volume::list(const Entry& folder) const {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder");
    }
    std::vector<Entry> out;
    if (folder.id == 0) {
        for (const auto& f : folders_) {
            out.push_back(f.entry);
        }
        return out;
    }
    if (folder.id > folders_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of the volume");
    }
    for (const usize i : folders_[static_cast<usize>(folder.id - 1)].files) {
        out.push_back(records_[i].entry);
    }
    return out;
}

/// Finds the folder, then the file in it.
Result<Entry> EmuE4Volume::find(std::string_view path) const {
    while (!path.empty() && path.front() == '/') {
        path.remove_prefix(1);
    }
    while (!path.empty() && path.back() == '/') {
        path.remove_suffix(1);
    }
    if (path.empty()) {
        return root_;
    }
    const auto slash = path.find('/');
    const std::string_view first = path.substr(0, slash);
    for (const auto& f : folders_) {
        if (!same_name(f.entry.name, first)) {
            continue;
        }
        if (slash == std::string_view::npos) {
            return f.entry;
        }
        const std::string_view rest = path.substr(slash + 1);
        for (const usize i : f.files) {
            if (same_name(records_[i].entry.name, rest)) {
                return records_[i].entry;
            }
        }
    }
    return fail(ErrorCode::not_found, "Not found: " + std::string(path));
}

/// Reads through the extents of the file.
Result<usize> EmuE4Volume::read(const Entry& file, u64 offset, std::span<u8> out) {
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

/// Finds the record by the entry ID.
Result<EmuE4File> EmuE4Volume::file_info(const Entry& file) const {
    const u64 index = file.id - (u64{1} << 32U);
    if (file.folder || file.id < (u64{1} << 32U) || index >= records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of the volume");
    }
    return records_[static_cast<usize>(index)].file;
}

/// Visits each folder, then its files.
Result<void> EmuE4Volume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) const {
    for (const auto& f : folders_) {
        const std::string folder = "/" + f.entry.name;
        if (!visit(folder, f.entry)) {
            return {};
        }
        for (const usize i : f.files) {
            if (!visit(folder + "/" + records_[i].entry.name, records_[i].entry)) {
                return {};
            }
        }
    }
    return {};
}

/// Reads block 0 and checks it.
bool has_emu_e4(BlockSource& source) {
    std::array<u8, kBlock> block{};
    if (source.block_count() * source.block_size() < kBlock || !source.read_bytes(0, block).ok()) {
        return false;
    }
    Header h;
    return parse_header(block, h);
}

/// Reads block 0, then the tables.
Result<EmuE4Volume> open_emu_e4(BlockSource& source) {
    std::array<u8, kBlock> block{};
    if (source.block_count() * source.block_size() < kBlock) {
        return fail(ErrorCode::parse, "The source has no E-mu E4 volume");
    }
    if (auto r = source.read_bytes(0, block); !r.ok()) {
        return r.error();
    }
    EmuE4Volume volume(source);
    if (auto r = volume.read_tables(block); !r.ok()) {
        return r.error();
    }
    return volume;
}

}  // namespace dc::fs
