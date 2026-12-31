// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/imd.hpp"

#include "sector_grid.hpp"

#include <deckcast/base/file_bytes.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <utility>

namespace dc::fs {

namespace {

/// The start of the file, and the byte that ends the comment.
constexpr std::array<u8, 4> kSignature{'I', 'M', 'D', ' '};
constexpr u8 kCommentEnd = 0x1A;
/// The head byte: the side, and the bits of the optional maps.
constexpr u8 kHeadMask = 0x01;
constexpr u8 kCylinderMap = 0x80;
constexpr u8 kHeadMap = 0x40;
/// The highest values of a track record.
constexpr u8 kMaxMode = 5;
constexpr u8 kMaxFmMode = 2;
constexpr u8 kMaxSizeCode = 6;
constexpr u8 kMaxSectorType = 8;
constexpr u8 kFirstErrorType = 5;

/// Gives the bytes of a file one part at a time.
class Parts {
public:
    /// Keeps the bytes.
    explicit Parts(std::span<const u8> bytes) noexcept : left_(bytes) {}

    /// Tells if there are no more bytes.
    [[nodiscard]] bool empty() const noexcept { return left_.empty(); }

    /// Takes the next count bytes. It gives false when there are fewer.
    bool take(usize count, std::span<const u8>& out) noexcept {
        if (left_.size() < count) {
            return false;
        }
        out = left_.first(count);
        left_ = left_.subspan(count);
        return true;
    }

private:
    std::span<const u8> left_;
};

/// The sectors of the file. A sector is a part of the file, or a part of fills (for a sector of one repeated byte).
struct ImdSectors {
    std::vector<detail::GridSector> sectors;
    std::vector<std::vector<u8>> fills;
    u32 cylinders{0};
    u32 errors{0};
};

/// Reads the record of one track side and adds its sectors. fm gets the density of the track. It gives false for a
/// record that is not valid or that is not complete.
bool read_track(Parts& parts, ImdSectors& out, bool& fm) {
    std::span<const u8> head;
    if (!parts.take(5, head) || head[0] > kMaxMode || head[4] > kMaxSizeCode) {
        return false;
    }
    fm = head[0] <= kMaxFmMode;
    const u32 cylinder = head[1];
    const u32 side = head[2] & kHeadMask;
    const usize count = head[3];
    const usize size = usize{128} << head[4];
    std::span<const u8> numbers;
    std::span<const u8> skipped;
    if (!parts.take(count, numbers) || ((head[2] & kCylinderMap) != 0 && !parts.take(count, skipped)) ||
        ((head[2] & kHeadMap) != 0 && !parts.take(count, skipped))) {
        return false;
    }
    out.cylinders = std::max(out.cylinders, cylinder + 1);
    for (const u8 number : numbers) {
        std::span<const u8> type;
        if (!parts.take(1, type) || type[0] > kMaxSectorType) {
            return false;
        }
        if (type[0] == 0) {
            continue;  // The sector could not be read.
        }
        const bool filled = type[0] % 2 == 0;
        std::span<const u8> data;
        if (!parts.take(filled ? 1 : size, data)) {
            return false;
        }
        if (filled) {
            data = out.fills.emplace_back(size, data[0]);
        }
        out.sectors.push_back({cylinder, side, number, data});
        out.errors += type[0] >= kFirstErrorType ? 1U : 0U;
    }
    return true;
}

}  // namespace

/// Compares the first 4 bytes.
bool is_imd_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, kSignature.size()> start{};
    return in.read(start.data(), start.size()) && std::memcmp(start.data(), kSignature.data(), start.size()) == 0;
}

/// Finds the end of the comment, then reads each track record and places the sectors.
Result<ImdDisk> decode_imd(std::span<const u8> file) {
    const auto end = std::find(file.begin(), file.end(), kCommentEnd);
    if (file.size() < kSignature.size() || !std::equal(kSignature.begin(), kSignature.end(), file.begin()) ||
        end == file.end()) {
        return fail(ErrorCode::parse, "The file is not an ImageDisk file");
    }
    ImdDisk disk;
    disk.comment.assign(file.begin(), end);
    Parts parts(file.subspan(static_cast<usize>(end - file.begin()) + 1));
    ImdSectors all;
    for (bool first = true; !parts.empty(); first = false) {
        bool fm = false;
        if (!read_track(parts, all, fm)) {
            return fail(ErrorCode::parse, "A track of the ImageDisk file is damaged");
        }
        disk.fm = first ? fm : disk.fm;
    }
    auto grid = detail::lay_out_sectors(all.sectors, all.cylinders);
    if (!grid) {
        return fail(ErrorCode::parse, "The ImageDisk file has no sector");
    }
    disk.cylinders = all.cylinders;
    disk.heads = grid->heads;
    disk.first_sector = grid->first_sector;
    disk.sectors_per_track = grid->sectors_per_track;
    disk.sector_size = grid->sector_size;
    disk.missing = grid->missing;
    disk.errors = all.errors;
    disk.image = std::move(grid->image);
    return disk;
}

/// Reads the whole file, decodes it and keeps the image in memory.
Result<std::unique_ptr<BlockSource>> open_imd_source(const std::filesystem::path& file) {
    auto bytes = read_whole_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto disk = decode_imd(bytes.value());
    if (!disk.ok()) {
        return disk.error();
    }
    const u32 block = disk.value().sector_size % 512 == 0 ? 512 : disk.value().sector_size;
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(disk.value().image), block));
}

}  // namespace dc::fs
