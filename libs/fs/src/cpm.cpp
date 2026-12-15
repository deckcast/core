// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/cpm.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <tuple>

namespace dc::fs {
namespace {

/// The bytes of a CP/M record.
constexpr u32 kRecord = 128;
/// The bytes of a directory entry.
constexpr u32 kEntry = 32;
/// The block of an extent that has no storage: it reads as zeros.
constexpr u64 kHole = ~u64{0};

/// The skew of the IBM 8-inch single-density disk: logical sector n is physical sector kSkew8[n] (from 0). It is the
/// fixed skew of 6 of CP/M 1 ("Sector skewing", seasip.info).
constexpr std::array<u8, 26> kSkew8{0, 6, 12, 18, 24, 4, 10, 16, 22, 2, 8, 14, 20,
                                    1, 7, 13, 19, 25, 5, 11, 17, 23, 3, 9, 15, 21};

/// The known formats. The Amstrad values come from the table "Some common Amstrad formats" of seasip.info.
const std::array<CpmFormat, 6> kFormats{{
    {"IBM 8-inch single density", 77, 1, 26, 128, 2, 1024, 64, kSkew8},
    {"Amstrad CPC data", 40, 1, 9, 512, 0, 1024, 64, {}},
    {"Amstrad CPC system", 40, 1, 9, 512, 2, 1024, 64, {}},
    {"Amstrad PCW 180 KB", 40, 1, 9, 512, 1, 1024, 64, {}},
    {"Amstrad PCW 720 KB", 80, 2, 9, 512, 1, 2048, 256, {}},
    {"Amstrad PCW16 1.44 MB", 80, 2, 18, 512, 1, 4096, 256, {}},
}};

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Gives the byte offset in the image of a 128-byte record of the data area (after the reserved tracks).
u64 record_offset(const CpmFormat& f, u64 record) noexcept {
    const u32 per_sector = f.sector_bytes / kRecord;
    const u64 sector_index = record / per_sector;
    const u64 track = f.reserved_tracks + sector_index / f.sectors;
    auto sector = static_cast<u32>(sector_index % f.sectors);
    if (!f.skew.empty() && sector < f.skew.size()) {
        sector = f.skew[sector];
    }
    return (track * f.sectors + sector) * f.sector_bytes + (record % per_sector) * kRecord;
}

/// Tells if a name byte (without its attribute bit) is a printable character.
bool name_byte_ok(u8 b) noexcept {
    const u8 c = b & 0x7FU;
    return c >= 0x20 && c < 0x7F && c != '.' && c != '/';
}

/// Makes "NAME.TYP" from the 11 bytes of an entry, without attribute bits and spaces.
std::string entry_name(const u8* e) {
    std::string name;
    for (u32 i = 1; i <= 8; ++i) {
        name += static_cast<char>(e[i] & 0x7FU);
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    std::string type;
    for (u32 i = 9; i <= 11; ++i) {
        type += static_cast<char>(e[i] & 0x7FU);
    }
    while (!type.empty() && type.back() == ' ') {
        type.pop_back();
    }
    return type.empty() ? name : name + "." + type;
}

/// Compares names without case.
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

/// The name of the folder of a user number.
std::string user_folder(u32 user) {
    return "USER " + std::to_string(user);
}

/// The entries of one file, with its facts, while the directory is read.
struct FileEntries {
    CpmFile file;                        ///< The facts.
    std::map<u32, const u8*> by_extent;  ///< The entries by their extent number.
};

/// Reads the directory of a format and checks its entries. It gives the files and the count of bad entries.
Result<std::vector<u8>> read_directory_bytes(BlockSource& source, const CpmFormat& f) {
    std::vector<u8> dir(usize{f.directory_entries} * kEntry);
    for (u32 r = 0; r < dir.size() / kRecord; ++r) {
        if (auto got = source.read_bytes(record_offset(f, r), std::span<u8>(dir).subspan(usize{r} * kRecord, kRecord));
            !got.ok()) {
            return got.error();
        }
    }
    return dir;
}

/// Tells if an entry of a file is valid for a format: a printable name, counts in range and blocks on the disk.
bool file_entry_ok(const u8* e, const CpmFormat& f) noexcept {
    for (u32 i = 1; i <= 11; ++i) {
        if (!name_byte_ok(e[i])) {
            return false;
        }
    }
    if (e[12] > 31 || e[14] > 63 || e[15] > 0x80) {
        return false;
    }
    const u32 dir_blocks = (f.directory_entries * kEntry + f.block_bytes - 1) / f.block_bytes;
    const bool wide = f.wide_blocks();
    for (u32 i = 0; i < (wide ? 8U : 16U); ++i) {
        const u32 b = wide ? le16(e + 16 + 2 * i) : e[16 + i];
        if (b != 0 && (b < dir_blocks || b >= f.blocks())) {
            return false;
        }
    }
    return true;
}

/// Counts the valid file entries and the bad entries of a directory.
std::pair<u32, u32> score_directory(std::span<const u8> dir, const CpmFormat& f) {
    u32 good = 0;
    u32 bad = 0;
    for (usize at = 0; at + kEntry <= dir.size(); at += kEntry) {
        const u8 u = dir[at];
        if (u == 0xE5 || (u >= 0x10 && u <= 0x21)) {
            continue;
        }
        if (u <= 15 && file_entry_ok(&dir[at], f)) {
            ++good;
        } else {
            ++bad;
        }
    }
    return {good, bad};
}

}  // namespace

/// Counts the whole blocks after the reserved tracks.
u32 CpmFormat::blocks() const noexcept {
    const u64 tracks = u64{cylinders} * heads;
    if (tracks <= reserved_tracks || block_bytes == 0) {
        return 0;
    }
    return static_cast<u32>((tracks - reserved_tracks) * sectors * sector_bytes / block_bytes);
}

/// Uses 1 KiB units with 8-bit block numbers and 2 KiB units with 16-bit numbers.
u32 CpmFormat::extent_mask() const noexcept {
    return wide_blocks() ? block_bytes / 2048 - 1 : block_bytes / 1024 - 1;
}

/// Gives the table.
std::span<const CpmFormat> cpm_formats() noexcept {
    return kFormats;
}

/// Looks for the name in the table.
const CpmFormat* find_cpm_format(std::string_view name) noexcept {
    for (const auto& f : kFormats) {
        if (same_name(f.name, name)) {
            return &f;
        }
    }
    return nullptr;
}

/// Reads the directory, joins the entries of each file in the order of their extents, and makes the extents.
Result<CpmVolume> open_cpm(BlockSource& source, const CpmFormat& f) {
    if (source.block_count() * source.block_size() < f.bytes() || f.blocks() == 0 || f.block_bytes < 1024 ||
        f.sector_bytes < kRecord) {
        return fail(ErrorCode::invalid_argument, "The image is smaller than the CP/M format " + std::string(f.name));
    }
    auto dir = read_directory_bytes(source, f);
    if (!dir.ok()) {
        return dir.error();
    }
    const auto [good, bad] = score_directory(dir.value(), f);
    if (bad > good) {
        return fail(ErrorCode::parse, "The directory does not fit the CP/M format " + std::string(f.name));
    }
    CpmVolume v(source, f);
    v.root_.name = "/";
    v.root_.folder = true;
    const bool wide = f.wide_blocks();
    const u32 exm = f.extent_mask();
    std::map<std::tuple<u32, std::string>, FileEntries> files;
    const auto& d = dir.value();
    for (usize at = 0; at + kEntry <= d.size(); at += kEntry) {
        const u8* e = &d[at];
        if (e[0] == 0x20) {
            v.label_ = entry_name(e);
            v.label_.erase(std::remove(v.label_.begin(), v.label_.end(), '.'), v.label_.end());
            continue;
        }
        if (e[0] > 15 || !file_entry_ok(e, f)) {
            continue;
        }
        auto& fe = files[{e[0], entry_name(e)}];
        fe.file.user = e[0];
        fe.file.name = entry_name(e);
        fe.file.read_only = (e[9] & 0x80U) != 0;
        fe.file.system = (e[10] & 0x80U) != 0;
        fe.file.archived = (e[11] & 0x80U) != 0;
        fe.by_extent[(32U * e[14] + e[12]) / (exm + 1)] = e;
    }
    const u32 per_block = f.block_bytes / kRecord;
    const u32 slots = wide ? 8U : 16U;
    for (auto& [key, fe] : files) {
        const auto& [last_extent, last] = *fe.by_extent.rbegin();
        fe.file.records = last_extent * (exm + 1) * 128U + (last[12] & exm) * 128U + last[15];
        CpmVolume::Record rec;
        rec.file = fe.file;
        rec.entry.name = fe.file.name;
        rec.entry.hidden = fe.file.system;
        rec.entry.size = u64{fe.file.records} * kRecord;
        rec.entry.id = v.records_.size() + 1;
        for (u32 r = 0; r < fe.file.records; ++r) {
            const u32 slot = r / per_block;
            const u32 extent = slot / slots;
            const auto it = fe.by_extent.find(extent);
            u32 block = 0;
            if (it != fe.by_extent.end()) {
                const u8* e = it->second;
                const u32 i = slot % slots;
                block = wide ? le16(e + 16 + 2 * i) : e[16 + i];
            }
            const u64 at_byte = block == 0 ? kHole : record_offset(f, u64{block} * per_block + r % per_block);
            auto& ex = rec.entry.extents;
            if (!ex.empty() && at_byte != kHole && ex.back().block != kHole &&
                ex.back().block + ex.back().length == at_byte) {
                ex.back().length += kRecord;
            } else if (!ex.empty() && at_byte == kHole && ex.back().block == kHole) {
                ex.back().length += kRecord;
            } else {
                ex.push_back({at_byte, kRecord});
            }
        }
        v.records_.push_back(std::move(rec));
    }
    return v;
}

/// Gives the user folders of the root, or the files of a user.
Result<std::vector<Entry>> CpmVolume::list(const Entry& folder) const {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder");
    }
    std::vector<Entry> out;
    const bool root = folder.id == 0;
    const u32 user = root ? 0 : static_cast<u32>(folder.id >> 32U);
    if (root) {
        std::vector<bool> used(16, false);
        for (const auto& r : records_) {
            used[r.file.user] = true;
        }
        for (u32 u = 1; u < 16; ++u) {
            if (used[u]) {
                Entry e;
                e.name = user_folder(u);
                e.folder = true;
                e.id = u64{u} << 32U;
                out.push_back(std::move(e));
            }
        }
    }
    std::vector<Entry> files;
    for (const auto& r : records_) {
        if (r.file.user == user) {
            files.push_back(r.entry);
        }
    }
    std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    out.insert(out.end(), files.begin(), files.end());
    return out;
}

/// Splits the path into an optional user folder and a name.
Result<Entry> CpmVolume::find(std::string_view path) const {
    while (!path.empty() && path.front() == '/') {
        path.remove_prefix(1);
    }
    while (!path.empty() && path.back() == '/') {
        path.remove_suffix(1);
    }
    if (path.empty()) {
        return root_;
    }
    u32 user = 0;
    const auto slash = path.find('/');
    std::string_view name = path;
    if (slash != std::string_view::npos) {
        const auto folder = path.substr(0, slash);
        name = path.substr(slash + 1);
        bool found = false;
        for (u32 u = 1; u < 16 && !found; ++u) {
            if (same_name(folder, user_folder(u))) {
                user = u;
                found = true;
            }
        }
        if (!found) {
            return fail(ErrorCode::not_found, "No such folder: " + std::string(folder));
        }
    }
    for (const auto& r : records_) {
        if (r.file.user == user && same_name(r.entry.name, name)) {
            return r.entry;
        }
    }
    if (slash == std::string_view::npos) {
        for (u32 u = 1; u < 16; ++u) {
            if (same_name(name, user_folder(u))) {
                for (const auto& r : records_) {
                    if (r.file.user == u) {
                        Entry e;
                        e.name = user_folder(u);
                        e.folder = true;
                        e.id = u64{u} << 32U;
                        return e;
                    }
                }
            }
        }
    }
    return fail(ErrorCode::not_found, "No such file: " + std::string(path));
}

/// Copies the bytes of the extents, with zeros for the parts without storage.
Result<usize> CpmVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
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
            const auto part = out.subspan(static_cast<usize>(done), static_cast<usize>(n));
            if (e.block == kHole) {
                std::fill(part.begin(), part.end(), u8{0});
            } else if (auto r = source_->read_bytes(e.block + inside, part); !r.ok()) {
                return r.error();
            }
            done += n;
        }
        pos += e.length;
    }
    return static_cast<usize>(done);
}

/// Gives the facts of the record of the entry.
Result<CpmFile> CpmVolume::file_info(const Entry& file) const {
    if (file.folder || file.id == 0 || file.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
    }
    return records_[static_cast<usize>(file.id - 1)].file;
}

/// Visits the files of user 0, then the files of each user folder.
Result<void> CpmVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) const {
    for (u32 u = 0; u < 16; ++u) {
        std::vector<const Record*> list;
        for (const auto& r : records_) {
            if (r.file.user == u) {
                list.push_back(&r);
            }
        }
        std::sort(list.begin(), list.end(),
                  [](const Record* a, const Record* b) { return a->entry.name < b->entry.name; });
        for (const auto* r : list) {
            const std::string path = (u == 0 ? "/" : "/" + user_folder(u) + "/") + r->entry.name;
            if (!visit(path, r->entry)) {
                return {};
            }
        }
    }
    return {};
}

/// Scores each format of the size of the source and keeps the best.
Result<const CpmFormat*> detect_cpm_format(BlockSource& source) {
    const u64 size = source.block_count() * source.block_size();
    const CpmFormat* best = nullptr;
    u32 best_good = 0;
    for (const auto& f : kFormats) {
        if (f.bytes() != size) {
            continue;
        }
        auto dir = read_directory_bytes(source, f);
        if (!dir.ok()) {
            continue;
        }
        const auto [good, bad] = score_directory(dir.value(), f);
        if (bad == 0 && (best == nullptr || good > best_good)) {
            best = &f;
            best_good = good;
        }
    }
    if (best == nullptr) {
        return fail(ErrorCode::not_found, "The image is not a CP/M disk of a known format");
    }
    return best;
}

}  // namespace dc::fs
