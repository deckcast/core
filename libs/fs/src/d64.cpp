// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/d64.hpp"

#include "deckcast/fs/extent_read.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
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
Result<std::vector<Entry>> D64Volume::list(const Entry& folder) {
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
Result<Entry> D64Volume::find(std::string_view path) {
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
    return read_byte_extents(*source_, file, offset, out);
}

/// Gives the record facts.
Result<D64File> D64Volume::file_info(const Entry& file) const {
    if (file.id == 0 || file.id > records_.size()) {
        return fail(ErrorCode::not_found, "The entry is not on this 1541 disk");
    }
    return records_[static_cast<usize>(file.id - 1)].file;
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

namespace {

/// The data bytes of one file sector (the first two bytes link to the next sector).
constexpr usize kD64DataBytes = 254;
/// The directory entries of a 35-track disk: 18 sectors of track 18 after the BAM, 8 entries in each.
constexpr usize kD64MaxFiles = 144;
/// The PETSCII padding of names.
constexpr u8 kPad = 0xA0;

/// Turns ASCII into the PETSCII bytes of a name: capitals stay, small letters become capitals, other printable
/// characters stay. It fails for a name that is too long or has a byte that is not printable ASCII.
Result<std::vector<u8>> petscii_bytes(std::string_view text, usize max, const char* what) {
    if (text.size() > max) {
        return fail(ErrorCode::invalid_argument,
                    std::string("The ") + what + " has more than " + std::to_string(max) + " characters");
    }
    std::vector<u8> out;
    for (const char ch : text) {
        const auto c = static_cast<u8>(ch);
        if (c < 0x20 || c >= 0x7F) {
            return fail(ErrorCode::invalid_argument, std::string("The ") + what + " has a character that is not ASCII");
        }
        out.push_back(c >= 'a' && c <= 'z' ? static_cast<u8>(c - 0x20) : c);
    }
    return out;
}

/// Hands out the free sectors of a 35-track disk as the 1541 does, and keeps the BAM.
class D64Allocator {
public:
    /// Marks all sectors of tracks 1 to 35 as free.
    D64Allocator() {
        for (u32 t = 1; t <= 35; ++t) {
            used_[t].assign(d64_sectors_in_track(t), false);
        }
    }

    /// Marks a sector as used.
    void take(u32 track, u32 sector) { used_[track][sector] = true; }

    /// Gives the next free sector for a file: on the current track with an interleave of 10, else on the next track
    /// out from track 18 (17, 19, 16, 20 and on). It gives no value when the disk is full.
    std::optional<std::pair<u32, u32>> next_file_sector() {
        if (track_ != 0) {
            if (auto s = free_on(track_, (sector_ + 10) % d64_sectors_in_track(track_)); s) {
                sector_ = *s;
                take(track_, sector_);
                return std::make_pair(track_, sector_);
            }
        }
        for (u32 d = 1; d <= 17; ++d) {
            for (const u32 t : {18 - d, 18 + d}) {
                if (t < 1 || t > 35) {
                    continue;
                }
                if (auto s = free_on(t, 0); s) {
                    track_ = t;
                    sector_ = *s;
                    take(track_, sector_);
                    return std::make_pair(track_, sector_);
                }
            }
        }
        return std::nullopt;
    }

    /// Writes the BAM entries of tracks 1 to 35 at bytes 4 to 143 of the BAM sector: the free count, then one bit
    /// for each sector (1 is free), sector 0 in bit 0 of the first byte.
    void write_bam(u8* bam) const {
        for (u32 t = 1; t <= 35; ++t) {
            u8* e = bam + 4 * t;
            u32 free = 0;
            for (u32 s = 0; s < used_[t].size(); ++s) {
                if (!used_[t][s]) {
                    ++free;
                    e[1 + s / 8] = static_cast<u8>(e[1 + s / 8] | (1U << (s % 8)));
                }
            }
            e[0] = static_cast<u8>(free);
        }
    }

private:
    /// Gives the first free sector of the track from a sector on, going round, or no value for a full track.
    [[nodiscard]] std::optional<u32> free_on(u32 track, u32 from) const {
        const auto n = static_cast<u32>(used_[track].size());
        for (u32 i = 0; i < n; ++i) {
            const u32 s = (from + i) % n;
            if (!used_[track][s]) {
                return s;
            }
        }
        return std::nullopt;
    }

    std::array<std::vector<bool>, 36> used_;  // The used sectors of each track (index 0 is not used).
    u32 track_{0};                            // The track of the last file sector, or 0.
    u32 sector_{0};                           // The last file sector.
};

}  // namespace

/// Checks the names and types, writes the files sector by sector, then the directory and the BAM.
Result<std::vector<u8>> make_d64_image(std::string_view label, std::string_view id, std::span<const D64NewFile> files) {
    auto disk_name = petscii_bytes(label, 16, "disk name");
    if (!disk_name.ok()) {
        return disk_name.error();
    }
    auto disk_id = petscii_bytes(id, 2, "disk ID");
    if (!disk_id.ok()) {
        return disk_id.error();
    }
    if (files.size() > kD64MaxFiles) {
        return fail(ErrorCode::invalid_argument, "A 1541 disk holds at most 144 files");
    }
    std::vector<u8> image(kSize35, 0);
    /// Gives the bytes of a sector of the image.
    const auto sector_at = [&image](u32 track, u32 sector) {
        return image.data() + static_cast<usize>(d64_sector_offset(track, sector).value());
    };
    D64Allocator alloc;
    alloc.take(18, 0);
    // The directory sectors of track 18, in the order of the 1541 (interleave 3).
    std::vector<u32> dir_order;
    for (u32 start = 1; start <= 3; ++start) {
        for (u32 s = start; s < 19; s += 3) {
            dir_order.push_back(s);
        }
    }
    struct Placed {
        std::vector<u8> name;
        u8 type;
        u32 track;
        u32 sector;
        u16 blocks;
    };
    std::vector<Placed> placed;
    for (const auto& f : files) {
        auto name = petscii_bytes(f.name, 16, "file name");
        if (!name.ok()) {
            return name.error();
        }
        if (name.value().empty()) {
            return fail(ErrorCode::invalid_argument, "A file on a 1541 disk needs a name");
        }
        const u8 kind = f.type & 0x07U;
        if (kind < 1 || kind > 3) {
            return fail(ErrorCode::invalid_argument, "The file type of " + f.name + " is not SEQ, PRG or USR");
        }
        for (const auto& p : placed) {
            if (p.name == name.value()) {
                return fail(ErrorCode::invalid_argument, "Two files have the name " + f.name);
            }
        }
        const usize count = std::max<usize>(1, (f.data.size() + kD64DataBytes - 1) / kD64DataBytes);
        std::vector<std::pair<u32, u32>> chain;
        for (usize i = 0; i < count; ++i) {
            auto at = alloc.next_file_sector();
            if (!at) {
                return fail(ErrorCode::invalid_argument, "The files do not fit on a 1541 disk");
            }
            chain.push_back(*at);
        }
        for (usize i = 0; i < count; ++i) {
            u8* sec = sector_at(chain[i].first, chain[i].second);
            const usize from = i * kD64DataBytes;
            const usize n = std::min(kD64DataBytes, f.data.size() - std::min(f.data.size(), from));
            std::copy_n(f.data.begin() + static_cast<std::ptrdiff_t>(std::min(from, f.data.size())), n, sec + 2);
            if (i + 1 < count) {
                sec[0] = static_cast<u8>(chain[i + 1].first);
                sec[1] = static_cast<u8>(chain[i + 1].second);
            } else {
                sec[0] = 0;
                sec[1] = static_cast<u8>(n + 1);  // The last used byte.
            }
        }
        placed.push_back({std::move(name).value(), static_cast<u8>(f.type | 0x80U), chain.front().first,
                          chain.front().second, static_cast<u16>(count)});
    }
    const usize dir_sectors = std::max<usize>(1, (placed.size() + 7) / 8);
    for (usize d = 0; d < dir_sectors; ++d) {
        alloc.take(18, dir_order[d]);
        u8* sec = sector_at(18, dir_order[d]);
        sec[0] = d + 1 < dir_sectors ? 18 : 0;
        sec[1] = d + 1 < dir_sectors ? static_cast<u8>(dir_order[d + 1]) : 0xFF;
        for (usize e = 0; e < 8 && d * 8 + e < placed.size(); ++e) {
            const auto& p = placed[d * 8 + e];
            u8* entry = sec + e * 32;
            entry[2] = p.type;
            entry[3] = static_cast<u8>(p.track);
            entry[4] = static_cast<u8>(p.sector);
            std::fill_n(entry + 5, 16, kPad);
            std::copy(p.name.begin(), p.name.end(), entry + 5);
            entry[30] = static_cast<u8>(p.blocks & 0xFFU);
            entry[31] = static_cast<u8>(p.blocks >> 8U);
        }
    }
    u8* bam = sector_at(18, 0);
    bam[0] = 18;
    bam[1] = 1;
    bam[2] = 'A';
    alloc.write_bam(bam);
    std::fill_n(bam + 0x90, 0xAB - 0x90, kPad);
    std::copy(disk_name.value().begin(), disk_name.value().end(), bam + 0x90);
    std::fill_n(bam + 0xA2, 2, kPad);
    std::copy(disk_id.value().begin(), disk_id.value().end(), bam + 0xA2);
    bam[0xA5] = '2';
    bam[0xA6] = 'A';
    return image;
}

}  // namespace dc::fs
