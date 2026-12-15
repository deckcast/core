// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/d64.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The directory track, and the sector of the BAM.
constexpr u32 kDirTrack = 18;
/// The bytes of a directory entry, and the entries in one sector.
constexpr usize kEntryBytes = 32;
constexpr usize kEntriesPerSector = 8;
/// The sizes of the four D64 kinds.
constexpr u64 kSize35 = 174848;
constexpr u64 kSize35Errors = 175531;
constexpr u64 kSize40 = 196608;
constexpr u64 kSize40Errors = 197376;
/// The sectors of a 35-track and of a 40-track disk.
constexpr u32 kSectors35 = 683;
constexpr u32 kSectors40 = 768;

/// Turns PETSCII bytes into a name: printable ASCII stays (except "/"), the shifted capitals $C1 to $DA become
/// capitals, and other bytes become "_". The $A0 padding at the end is left out.
std::string petscii_name(std::span<const u8> bytes) {
    usize n = bytes.size();
    while (n > 0 && bytes[n - 1] == 0xA0) {
        --n;
    }
    std::string name;
    for (usize i = 0; i < n; ++i) {
        const u8 c = bytes[i];
        if (c >= 0x20 && c < 0x7F && c != '/') {
            name += static_cast<char>(c);
        } else if (c >= 0xC1 && c <= 0xDA) {
            name += static_cast<char>(c - 0x80);
        } else if (c == 0xA0) {
            name += ' ';
        } else {
            name += '_';
        }
    }
    return name;
}

/// Tells if two names are the same without case.
bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// Gives the tracks and the error-byte flag of an image size, or 0 tracks for a size that is not a D64.
std::pair<u32, bool> d64_kind(u64 size) {
    if (size == kSize35) {
        return {35, false};
    }
    if (size == kSize35Errors) {
        return {35, true};
    }
    if (size == kSize40) {
        return {40, false};
    }
    if (size == kSize40Errors) {
        return {40, true};
    }
    // Some dumps have a few sectors more than 35 tracks. They read as 35 tracks.
    if (size > kSize35 && size < kSize40) {
        return {35, false};
    }
    return {0, false};
}

}  // namespace

/// Uses the zones of the 1541.
u32 d64_sectors_in_track(u32 track) noexcept {
    if (track < 1 || track > 40) {
        return 0;
    }
    if (track <= 17) {
        return 21;
    }
    if (track <= 24) {
        return 19;
    }
    if (track <= 30) {
        return 18;
    }
    return 17;
}

/// Adds the sectors of the tracks before the track.
Result<u64> d64_sector_offset(u32 track, u32 sector) noexcept {
    if (sector >= d64_sectors_in_track(track)) {
        return fail(ErrorCode::invalid_argument, "The 1541 disk has no such track and sector");
    }
    u64 index = 0;
    for (u32 t = 1; t < track; ++t) {
        index += d64_sectors_in_track(t);
    }
    return (index + sector) * kD64SectorBytes;
}

/// Names the low three bits.
const char* d64_type_name(u8 type) noexcept {
    switch (type & 0x07U) {
        case 0: return "DEL";
        case 1: return "SEQ";
        case 2: return "PRG";
        case 3: return "USR";
        case 4: return "REL";
        default: return "???";
    }
}

/// Checks the size and the BAM.
bool has_d64(BlockSource& source) {
    const u64 size = source.block_count() * source.block_size();
    if (d64_kind(size).first == 0) {
        return false;
    }
    std::array<u8, kD64SectorBytes> bam{};
    if (!source.read_bytes(d64_sector_offset(kDirTrack, 0).value(), bam).ok()) {
        return false;
    }
    const bool version = bam[2] == 0x41 || bam[2] == 0x00 || bam[2] == 0x50;
    const bool dos_type = std::isdigit(bam[0xA5]) != 0 && std::isalpha(bam[0xA6]) != 0;
    return version && dos_type;
}

/// Reads the BAM, then the directory.
Result<D64Volume> open_d64(BlockSource& source) {
    if (!has_d64(source)) {
        return fail(ErrorCode::parse, "The source has no Commodore 1541 disk image (D64)");
    }
    D64Volume volume(source);
    auto& info = volume.info_;
    std::tie(info.tracks, info.has_error_bytes) = d64_kind(source.block_count() * source.block_size());
    std::array<u8, kD64SectorBytes> bam{};
    if (auto r = source.read_bytes(d64_sector_offset(kDirTrack, 0).value(), bam); !r.ok()) {
        return r.error();
    }
    info.label = petscii_name(std::span<const u8>(bam).subspan(0x90, 16));
    info.id = petscii_name(std::span<const u8>(bam).subspan(0xA2, 2));
    info.dos_type = petscii_name(std::span<const u8>(bam).subspan(0xA5, 2));
    for (u32 t = 1; t <= 35; ++t) {
        if (t != kDirTrack) {
            info.free_blocks += bam[4 * t];
        }
    }
    volume.root_.folder = true;
    volume.root_.name = "/";
    if (auto r = volume.read_directory(); !r.ok()) {
        return r.error();
    }
    return volume;
}

/// Follows the links, with a set of the sectors seen against loops.
Result<std::vector<Extent>> D64Volume::chain(u32 track, u32 sector) {
    std::vector<Extent> extents;
    std::set<std::pair<u32, u32>> seen;
    std::array<u8, kD64SectorBytes> data{};
    while (track != 0) {
        if (track > info_.tracks || !seen.insert({track, sector}).second) {
            return fail(ErrorCode::parse, "The sector chain of a 1541 file is broken or loops");
        }
        auto at = d64_sector_offset(track, sector);
        if (!at.ok()) {
            return at.error();
        }
        if (auto r = source_->read_bytes(at.value(), data); !r.ok()) {
            return r.error();
        }
        // The last sector gives its last used byte in the second byte.
        const u64 used = data[0] == 0 ? (data[1] >= 2 ? u64{data[1]} - 1U : 0U) : kD64SectorBytes - 2;
        if (used > 0) {
            if (!extents.empty() && extents.back().block + extents.back().length == at.value() + 2) {
                extents.back().length += used;
            } else {
                extents.push_back({at.value() + 2, used});
            }
        }
        track = data[0];
        sector = data[1];
    }
    return extents;
}

/// Reads the eight entries of each directory sector. A scratched entry is counted and left out.
Result<void> D64Volume::read_directory() {
    std::set<std::pair<u32, u32>> seen;
    std::array<u8, kD64SectorBytes> data{};
    u32 track = kDirTrack;
    u32 sector = 1;
    while (track != 0) {
        if (track > info_.tracks || !seen.insert({track, sector}).second) {
            break;  // A broken or looping directory chain ends the directory.
        }
        auto at = d64_sector_offset(track, sector);
        if (!at.ok()) {
            break;
        }
        if (auto r = source_->read_bytes(at.value(), data); !r.ok()) {
            return r.error();
        }
        for (usize i = 0; i < kEntriesPerSector; ++i) {
            const u8* p = data.data() + i * kEntryBytes;
            const u8 type = p[2];
            if ((type & 0x07U) == 0 && (type & 0x80U) == 0) {
                if (p[3] != 0 || p[5] != 0) {
                    ++info_.deleted;
                }
                continue;
            }
            Record rec;
            rec.file.type = type;
            rec.file.locked = (type & 0x40U) != 0;
            rec.file.closed = (type & 0x80U) != 0;
            rec.file.first_track = p[3];
            rec.file.first_sector = p[4];
            rec.file.record_length = (type & 0x07U) == 4 ? p[0x17] : u8{0};
            rec.file.blocks = static_cast<u16>(p[0x1E] | (p[0x1F] << 8U));
            rec.file.raw_name = petscii_name(std::span<const u8>(p + 5, 16));
            std::string name = rec.file.raw_name.empty() ? std::string("_") : rec.file.raw_name;
            std::string ext = d64_type_name(type);
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            rec.entry.name = name + "." + ext;
            auto extents = chain(p[3], p[4]);
            if (extents.ok()) {
                rec.entry.extents = std::move(extents).value();
                for (const auto& e : rec.entry.extents) {
                    rec.entry.size += e.length;
                }
            }
            rec.entry.id = records_.size() + 1;
            records_.push_back(std::move(rec));
        }
        track = data[0];
        sector = data[1];
    }
    return {};
}

/// Gives the entries of the root folder.
Result<std::vector<Entry>> D64Volume::list(const Entry& folder) const {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder");
    }
    std::vector<Entry> out;
    out.reserve(records_.size());
    for (const auto& rec : records_) {
        out.push_back(rec.entry);
    }
    return out;
}

/// Finds the name in the root folder.
Result<Entry> D64Volume::find(std::string_view path) const {
    while (!path.empty() && path.front() == '/') {
        path.remove_prefix(1);
    }
    if (path.empty()) {
        return root_;
    }
    for (const auto& rec : records_) {
        if (same_name(rec.entry.name, path)) {
            return rec.entry;
        }
    }
    return fail(ErrorCode::not_found, "Not found: " + std::string(path));
}

/// Copies the bytes from the extents.
Result<usize> D64Volume::read(const Entry& file, u64 offset, std::span<u8> out) {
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

/// Gives the record facts.
Result<D64File> D64Volume::file_info(const Entry& file) const {
    if (file.id == 0 || file.id > records_.size()) {
        return fail(ErrorCode::not_found, "The entry is not on this 1541 disk");
    }
    return records_[static_cast<usize>(file.id - 1)].file;
}

/// Visits each file of the root folder.
Result<void> D64Volume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) const {
    for (const auto& rec : records_) {
        if (!visit("/" + rec.entry.name, rec.entry)) {
            break;
        }
    }
    return {};
}

/// Reads one sector of the image.
Result<void> D64Volume::read_sector(u32 track, u32 sector, std::span<u8, kD64SectorBytes> out) {
    if (track > info_.tracks) {
        return fail(ErrorCode::invalid_argument, "The image has no such track");
    }
    auto at = d64_sector_offset(track, sector);
    if (!at.ok()) {
        return at.error();
    }
    return source_->read_bytes(at.value(), out);
}

/// Reads the error byte after the sectors.
Result<u8> D64Volume::error_byte(u32 track, u32 sector) {
    if (track > info_.tracks) {
        return fail(ErrorCode::invalid_argument, "The image has no such track");
    }
    auto at = d64_sector_offset(track, sector);
    if (!at.ok()) {
        return at.error();
    }
    if (!info_.has_error_bytes) {
        return u8{1};
    }
    const u64 sectors = info_.tracks == 40 ? kSectors40 : kSectors35;
    std::array<u8, 1> b{};
    if (auto r = source_->read_bytes(sectors * kD64SectorBytes + at.value() / kD64SectorBytes, b); !r.ok()) {
        return r.error();
    }
    return b[0];
}

}  // namespace dc::fs
