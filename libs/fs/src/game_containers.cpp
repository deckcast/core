// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The image containers of GameCube, Wii and Wii U discs that are a table of blocks: GCZ, WBFS, the CISO of Nintendo
// discs, and WUX. No source code of another program was read. The layouts are in the format note
// console-discs-format.md; docs/modules/fs.md tells what was checked.

#include "le_bytes.hpp"
#include "packed_internal.hpp"
#include "wia.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The first bytes of a GCZ file: B10BC001h, little-endian.
constexpr std::array<u8, 4> kGczMagic{0x01, 0xC0, 0x0B, 0xB1};
/// The first bytes of a WUX file: "WUX0", then 1099D02Eh, little-endian.
constexpr std::array<u8, 8> kWuxMagic{'W', 'U', 'X', '0', 0x2E, 0xD0, 0x99, 0x10};
/// The bytes of the header of a Nintendo CISO file: the magic, the block size, and one byte for each block.
constexpr usize kCisoHeader = 0x8000;
/// The largest block size that the readers accept.
constexpr u64 kMaxBlock = u64{1} << 26U;
/// The most blocks that the readers accept.
constexpr u64 kMaxBlocks = u64{1} << 28U;
/// The sectors of 32 KiB of a Wii disc with two layers, which is the size that a WBFS block table is for.
constexpr u64 kWiiSectors = 286864;

/// Tells if a value is a power of two.
bool is_power_of_two(u64 v) noexcept {
    return v != 0 && (v & (v - 1)) == 0;
}

/// The error of a file whose header is damaged.
Error damaged(const RandomFile& file, const char* format) {
    return fail(ErrorCode::parse, name_of(file.path()) + " has a damaged " + format + " header");
}

/// Tells if a header is that of a Nintendo CISO file, not of a CISO file of the PSP: the block size is at byte 4, and
/// each byte of the map is 0 or 1. The PSP format has the size of its header there, which is 24 or 0.
bool is_nintendo_ciso(RandomFile& file) {
    std::vector<u8> h(kCisoHeader);
    if (file.size() < kCisoHeader || !file.read(0, h).ok() || std::memcmp(h.data(), "CISO", 4) != 0) {
        return false;
    }
    const u32 block = le32(&h[4]);
    return is_power_of_two(block) && block >= kCisoHeader && block <= kMaxBlock &&
           std::all_of(h.begin() + 8, h.end(), [](u8 b) { return b <= 1; });
}

/// GCZ: a 32-byte header (the size of the stored data at byte 8, the size of the image at 16, the block size at 24 and
/// the blocks at 28), a 64-bit offset for each block, a checksum for each block, and the data. The high bit of an
/// offset marks a block that is not compressed.
Result<std::unique_ptr<PackedByteSource>> open_gcz(std::unique_ptr<RandomFile> file) {
    std::array<u8, 32> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const u64 stored = le64(&h[8]);
    const u64 size = le64(&h[16]);
    const u32 block = le32(&h[24]);
    const u64 count = le32(&h[28]);
    const u64 data = h.size() + count * 12;
    if (!is_power_of_two(block) || block > kMaxBlock || count > kMaxBlocks || data > file->size() ||
        size > count * block) {
        return damaged(*file, "GCZ");
    }
    std::vector<u8> raw(static_cast<usize>(count * 8));
    if (auto r = file->read(h.size(), raw); !r.ok()) {
        return r.error();
    }
    constexpr u64 kPlain = u64{1} << 63U;
    std::vector<TableBlock> blocks(static_cast<usize>(count));
    for (usize i = 0; i < blocks.size(); ++i) {
        const u64 entry = le64(&raw[i * 8]);
        const u64 from = entry & ~kPlain;
        const u64 to = i + 1 < blocks.size() ? le64(&raw[(i + 1) * 8]) & ~kPlain : stored;
        if (to < from || to - from > u64{block} * 2) {
            return fail(ErrorCode::parse, name_of(file->path()) + " has a damaged GCZ block table");
        }
        blocks[i] = {data + from, static_cast<u32>(to - from),
                     (entry & kPlain) != 0 ? BlockKind::plain : BlockKind::zlib};
    }
    return table_of_one_file(std::move(file), std::move(blocks), block, size, PackedFormat::gcz);
}

/// The blocks of an image with holes, from the number of each block in the data. It adds the blocks in order.
class HoleTable {
public:
    /// Keeps the block size and the bytes of the data. A block that starts after them is damaged.
    HoleTable(u32 block, u64 data_bytes) noexcept : block_(block), data_bytes_(data_bytes) {}

    /// Adds a block that is not in the data.
    void add_hole() { blocks_.push_back({}); }
    /// Adds a block at an offset of the data. It gives false for an offset after the end. The last block of a file can
    /// be short.
    bool add(u64 offset) {
        if (offset >= data_bytes_) {
            return false;
        }
        const u64 bytes = std::min<u64>(block_, data_bytes_ - offset);
        end_ = blocks_.size() * u64{block_} + bytes;
        blocks_.push_back({offset, static_cast<u32>(bytes), BlockKind::plain});
        return true;
    }
    /// Gives the bytes of the image: to the end of the last block in the data. These containers do not keep the size.
    [[nodiscard]] u64 size() const noexcept { return end_; }
    /// Gives the blocks.
    [[nodiscard]] std::vector<TableBlock> take() { return std::move(blocks_); }

private:
    std::vector<TableBlock> blocks_;
    u32 block_;
    u64 data_bytes_;
    u64 end_{0};
};

/// The CISO of Nintendo discs: the blocks whose map byte is 1 are after the header, in order.
Result<std::unique_ptr<PackedByteSource>> open_nintendo_ciso(std::unique_ptr<RandomFile> file) {
    std::vector<u8> h(kCisoHeader);
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const u32 block = le32(&h[4]);
    HoleTable table(block, file->size());
    u64 at = kCisoHeader;
    for (usize i = 8; i < h.size(); ++i) {
        if (h[i] == 0) {
            table.add_hole();
        } else if (table.add(at)) {
            at += block;
        } else {
            return fail(ErrorCode::parse, name_of(file->path()) + " ends before its data");
        }
    }
    const u64 size = table.size();
    return table_of_one_file(std::move(file), table.take(), block, size, PackedFormat::nintendo_ciso);
}

/// Opens the parts of a WBFS file: game.wbfs, then game.wbf1, game.wbf2 and so on.
std::vector<std::unique_ptr<RandomFile>> wbfs_files(std::unique_ptr<RandomFile> first) {
    std::vector<std::unique_ptr<RandomFile>> files;
    auto path = first->path();
    files.push_back(std::move(first));
    for (char n = '1'; n <= '9'; ++n) {
        path.replace_extension(std::string(".wbf") + n);
        auto next = RandomFile::open(path);
        if (!next.ok()) {
            break;
        }
        files.push_back(std::move(next).value());
    }
    return files;
}

/// WBFS: a header with the size of a disk sector (bits, byte 8), the size of a WBFS block (bits, byte 9) and one byte
/// for each disc from byte 12. The facts of a disc start at a disk sector: 256 bytes of the disc header, then a 16-bit
/// big-endian WBFS block number for each block of the disc. Number 0 is a block that is not there. The reader opens
/// the first disc.
Result<std::unique_ptr<PackedByteSource>> open_wbfs(std::unique_ptr<RandomFile> file) {
    std::array<u8, 512> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const u32 sector_bits = h[8];
    const u32 block_bits = h[9];
    if (sector_bits < 9 || sector_bits > 15 || block_bits < 15 || block_bits > 26) {
        return damaged(*file, "WBFS");
    }
    const auto slot = std::find_if(h.begin() + 12, h.end(), [](u8 used) { return used != 0; });
    if (slot == h.end()) {
        return fail(ErrorCode::parse, name_of(file->path()) + " has no disc");
    }
    const u32 block = u32{1} << block_bits;
    const u64 sector = u64{1} << sector_bits;
    const u64 count = kWiiSectors >> (block_bits - 15);
    const u64 info_bytes = (0x100 + count * 2 + sector - 1) / sector * sector;
    std::vector<u8> map(static_cast<usize>(count * 2));
    const u64 info = sector + static_cast<u64>(slot - (h.begin() + 12)) * info_bytes;
    if (auto r = file->read(info + 0x100, map); !r.ok()) {
        return r.error();
    }
    auto files = wbfs_files(std::move(file));
    std::vector<DataPart> parts;
    u64 bytes = 0;
    for (usize i = 0; i < files.size(); ++i) {
        parts.push_back({bytes, files[i]->size(), i, 0});
        bytes += files[i]->size();
    }
    HoleTable table(block, bytes);
    for (usize i = 0; i < count; ++i) {
        const u64 number = be16(&map[i * 2]);
        if (number == 0) {
            table.add_hole();
        } else if (!table.add(number * block)) {
            return fail(ErrorCode::parse, name_of(files.front()->path()) + " ends before its data");
        }
    }
    const u64 size = table.size();
    return make_table_source(std::move(files), std::move(parts), table.take(), block, size, PackedFormat::wbfs);
}

/// WUX: a 32-byte header (the sector size at byte 8 and the size of the image at 16), a 32-bit number for each sector
/// of the image, and the different sectors from the next multiple of the sector size.
Result<std::unique_ptr<PackedByteSource>> open_wux(std::unique_ptr<RandomFile> file) {
    std::array<u8, 32> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const u32 sector = le32(&h[8]);
    const u64 size = le64(&h[16]);
    if (!is_power_of_two(sector) || sector < 256 || sector > kMaxBlock || size > kMaxBlocks * sector) {
        return damaged(*file, "WUX");
    }
    const u64 count = (size + sector - 1) / sector;
    const u64 data = (h.size() + count * 4 + sector - 1) / sector * sector;
    if (data > file->size()) {
        return damaged(*file, "WUX");
    }
    std::vector<u8> raw(static_cast<usize>(count * 4));
    if (auto r = file->read(h.size(), raw); !r.ok()) {
        return r.error();
    }
    std::vector<TableBlock> blocks(static_cast<usize>(count));
    for (usize i = 0; i < blocks.size(); ++i) {
        blocks[i] = {data + u64{le32(&raw[i * 4])} * sector, sector, BlockKind::plain};
    }
    return table_of_one_file(std::move(file), std::move(blocks), sector, size, PackedFormat::wux);
}

}  // namespace

/// The signatures at byte 0, and the map of a Nintendo CISO file.
PackedFormat detect_game_container(const std::filesystem::path& path) {
    auto file = RandomFile::open(path);
    std::array<u8, 8> m{};
    if (!file.ok() || file.value()->size() < m.size() || !file.value()->read(0, m).ok()) {
        return PackedFormat::unknown;
    }
    if (std::equal(kGczMagic.begin(), kGczMagic.end(), m.begin())) {
        return PackedFormat::gcz;
    }
    if (m == kWuxMagic) {
        return PackedFormat::wux;
    }
    if (std::memcmp(m.data(), "WBFS", 4) == 0) {
        return PackedFormat::wbfs;
    }
    if (std::memcmp(m.data(), "WIA\x01", 4) == 0) {
        return PackedFormat::wia;
    }
    if (std::memcmp(m.data(), "RVZ\x01", 4) == 0) {
        return PackedFormat::rvz;
    }
    return is_nintendo_ciso(*file.value()) ? PackedFormat::nintendo_ciso : PackedFormat::unknown;
}

/// Each format to its reader.
Result<std::unique_ptr<PackedByteSource>> open_game_container(std::unique_ptr<RandomFile> file, PackedFormat format) {
    switch (format) {
        case PackedFormat::gcz: return open_gcz(std::move(file));
        case PackedFormat::wbfs: return open_wbfs(std::move(file));
        case PackedFormat::nintendo_ciso: return open_nintendo_ciso(std::move(file));
        case PackedFormat::wux: return open_wux(std::move(file));
        case PackedFormat::wia:
        case PackedFormat::rvz: return open_wia(std::move(file), format);
        default: return fail(ErrorCode::invalid_argument, "Not a container of a game disc");
    }
}

}  // namespace dc::fs::detail
