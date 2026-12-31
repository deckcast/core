// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/hfe.hpp"

#include "checksum.hpp"
#include "deckcast/fs/amiga_track.hpp"
#include "image_io.hpp"
#include "le_bytes.hpp"
#include "sector_grid.hpp"

#include <deckcast/base/file_bytes.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace dc::fs {

using detail::be16;
using detail::crc16_ccitt;
using detail::le16;

namespace {

/// The header bytes, the bytes of one track block, and the most tracks of the track table.
constexpr usize kHeaderBytes = 512;
constexpr usize kBlockBytes = 512;
constexpr usize kSideBytes = 256;
constexpr u32 kMaxTracks = 256;
/// The MFM cells of the A1h sync mark with its missing clock bit.
constexpr u32 kMfmSync = 0x4489;
/// The FM cells of the address marks, which leave out some clock bits: the ID mark, the data mark and the deleted data
/// mark.
constexpr u32 kFmIdMark = 0xF57E;
constexpr u32 kFmDataMark = 0xF56F;
constexpr u32 kFmDeletedMark = 0xF56A;
/// The address marks.
constexpr u8 kIdMark = 0xFE;
constexpr u8 kDataMark = 0xFB;
constexpr u8 kDeletedMark = 0xF8;
/// The cells (bits) that a data mark can be after its sector header: the gap of the controllers is much shorter.
constexpr usize kMaxHeaderToData = 16 * 80;
/// The largest sector size code: 128 << 6 = 8192 bytes.
constexpr u8 kMaxSizeCode = 6;

/// The CRC of the three A1h sync bytes, the start value of each mark.
u16 sync_crc() {
    static constexpr std::array<u8, 3> kSync{0xA1, 0xA1, 0xA1};
    return crc16_ccitt(kSync, 0xFFFF);
}

/// Makes the table that reverses the bit order of a byte.
constexpr std::array<u8, 256> make_reverse_table() {
    std::array<u8, 256> table{};
    for (u32 n = 0; n < 256; ++n) {
        u32 r = 0;
        for (u32 k = 0; k < 8; ++k) {
            r |= ((n >> k) & 1U) << (7U - k);
        }
        table[n] = static_cast<u8>(r);
    }
    return table;
}

/// The bit reverse table.
constexpr std::array<u8, 256> kReverse = make_reverse_table();

/// The cells of one track side, as bits.
class Cells {
public:
    /// Keeps the bytes of the side (least significant bit first).
    explicit Cells(std::span<const u8> bytes) : bytes_(bytes) {}

    /// Gives the cells.
    [[nodiscard]] usize size() const noexcept { return bytes_.size() * 8; }
    /// Gives one cell.
    [[nodiscard]] u32 at(usize i) const noexcept { return (u32{bytes_[i / 8]} >> (i % 8U)) & 1U; }
    /// Gives 16 cells from i as a number, the first cell in the high bit, or no value past the end.
    [[nodiscard]] bool raw16(usize i, u32& out) const noexcept {
        if (i + 16 > size()) {
            return false;
        }
        out = 0;
        for (usize k = 0; k < 16; ++k) {
            out = (out << 1U) | at(i + k);
        }
        return true;
    }
    /// Decodes one byte from 16 cells at i: the data bit is the second cell of each pair.
    [[nodiscard]] bool byte(usize i, u8& out) const noexcept {
        if (i + 16 > size()) {
            return false;
        }
        const usize first = i / 8;
        u32 word = u32{bytes_[first]} | (u32{bytes_[first + 1]} << 8U);
        if (first + 2 < bytes_.size()) {
            word |= u32{bytes_[first + 2]} << 16U;
        }
        // Cell k of the window is bit k. Gather the odd cells (the data cells) into the low byte.
        u32 x = (word >> (i % 8U + 1U)) & 0x5555U;
        x = (x | (x >> 1U)) & 0x3333U;
        x = (x | (x >> 2U)) & 0x0F0FU;
        x = (x | (x >> 4U)) & 0x00FFU;
        // The first data cell is the most significant bit of the byte.
        out = kReverse[x];
        return true;
    }

private:
    std::span<const u8> bytes_;
};

/// Reads count bytes from cell at, and moves at past them. It gives false when the cells end first.
bool read_cells(const Cells& cells, usize& at, std::span<u8> out) noexcept {
    for (u8& b : out) {
        if (!cells.byte(at, b)) {
            return false;
        }
        at += 16;
    }
    return true;
}

/// The sectors of one track side in the making. It pairs each sector header with the data that follows it. MFM and FM
/// tracks have the same fields and CRCs after the address mark.
class SectorPairs {
public:
    /// Keeps the cells and the start value of the CRC of each mark.
    SectorPairs(const Cells& cells, u16 crc_start) noexcept : cells_(cells), crc_start_(crc_start) {}

    /// Reads the sector header after the ID mark. at is the first cell after the mark and moves past the header. start
    /// is the cell where the mark starts. It gives false when the cells end first.
    bool header(usize& at, usize start) {
        std::array<u8, 7> h{kIdMark};
        if (!read_cells(cells_, at, std::span(h).subspan(1))) {
            return false;
        }
        header_ = HfeSector{};
        header_.cell = start;
        header_.cylinder = h[1];
        header_.head = h[2];
        header_.sector = h[3];
        header_.size = 128U << std::min<u8>(h[4], kMaxSizeCode);
        header_.header_ok = crc16_ccitt(std::span<const u8>(h).first(5), crc_start_) == be16(&h[5]);
        header_end_ = at;
        waiting_ = true;
        return true;
    }

    /// Tells if a data mark at a cell belongs to the last sector header.
    [[nodiscard]] bool takes_data(usize at) const noexcept { return waiting_ && at - header_end_ < kMaxHeaderToData; }

    /// Reads the data after a data mark, and adds the sector. at is the first cell after the mark and moves past the
    /// data. It gives false when the cells end first.
    bool data(usize& at, u8 mark) {
        HfeSector s = header_;
        waiting_ = false;
        s.deleted = mark == kDeletedMark;
        s.data.resize(s.size);
        std::array<u8, 2> crc{};
        if (!read_cells(cells_, at, s.data) || !read_cells(cells_, at, crc)) {
            return false;
        }
        const std::array<u8, 1> m{mark};
        s.data_ok = crc16_ccitt(s.data, crc16_ccitt(m, crc_start_)) == be16(crc.data());
        sectors_.push_back(std::move(s));
        return true;
    }

    /// Gives the sectors.
    [[nodiscard]] std::vector<HfeSector> take() noexcept { return std::move(sectors_); }

private:
    const Cells& cells_;
    u16 crc_start_;
    HfeSector header_;
    usize header_end_{0};
    bool waiting_{false};  ///< The last header has no data yet.
    std::vector<HfeSector> sectors_;
};

/// Decodes an FM track that stores each cell one time. The address marks have their own cells, so there is no sync
/// mark before them.
std::vector<HfeSector> decode_fm_cells(std::span<const u8> bytes) {
    const Cells cells(bytes);
    SectorPairs pairs(cells, 0xFFFF);
    u32 reg = 0;
    for (usize i = 0; i < cells.size(); ++i) {
        reg = ((reg << 1U) | cells.at(i)) & 0xFFFFU;
        usize at = i + 1;
        if (reg == kFmIdMark) {
            if (!pairs.header(at, i)) {
                break;
            }
        } else if ((reg == kFmDataMark || reg == kFmDeletedMark) && pairs.takes_data(at)) {
            if (!pairs.data(at, reg == kFmDataMark ? kDataMark : kDeletedMark)) {
                break;
            }
        } else {
            continue;
        }
        i = at - 1;
        reg = 0;
    }
    return pairs.take();
}

/// Keeps every second cell of a track, from cell phase (0 or 1).
std::vector<u8> every_second_cell(std::span<const u8> bytes, u32 phase) {
    std::vector<u8> out(bytes.size() / 2, 0);
    for (usize i = 0; i < out.size(); ++i) {
        // Gather the bits phase, phase + 2, ... of two bytes into one byte.
        u32 x = ((u32{bytes[2 * i]} | (u32{bytes[2 * i + 1]} << 8U)) >> phase) & 0x5555U;
        x = (x | (x >> 1U)) & 0x3333U;
        x = (x | (x >> 2U)) & 0x0F0FU;
        out[i] = static_cast<u8>(x | (x >> 4U));
    }
    return out;
}

/// Reverses the bit order of a byte.
constexpr u8 reverse_bits(u8 b) {
    return kReverse[b];
}

/// Gives the HFEv3 opcode (F0h to F4h) that a stored byte holds, or 0 for cell data. Writers store the opcode as the
/// plain byte or with its bits in reverse order. Both forms are illegal MFM, so a cell byte cannot match them.
constexpr u8 v3_opcode(u8 b) {
    if (b >= 0xF0 && b <= 0xF4) {
        return b;
    }
    const u8 r = reverse_bits(b);
    return r >= 0xF0 && r <= 0xF4 ? r : u8{0};
}

/// Removes the opcodes of an HFEv3 side stream and packs the cells again (least significant bit first). F0h (no
/// operation), F1h (index) and F4h (random) take one byte; F2h (bit rate) takes two; F3h LL takes two and leaves out
/// the first LL cells of the next byte. A parameter byte has the same bit order as its opcode.
std::vector<u8> strip_v3_opcodes(std::span<const u8> side) {
    std::vector<u8> out;
    out.reserve(side.size());
    u32 acc = 0;
    u32 bits = 0;
    u32 skip = 0;
    for (usize i = 0; i < side.size(); ++i) {
        const u8 b = side[i];
        const u8 op = v3_opcode(b);
        if (op == 0xF0 || op == 0xF1 || op == 0xF4) {
            continue;
        }
        if (op == 0xF2) {
            ++i;
            continue;
        }
        if (op == 0xF3) {
            if (i + 1 < side.size()) {
                const u8 arg = op == b ? side[i + 1] : reverse_bits(side[i + 1]);
                skip = arg & 7U;
            }
            ++i;
            continue;
        }
        for (u32 k = skip; k < 8; ++k) {
            acc |= ((u32{b} >> k) & 1U) << bits;
            if (++bits == 8) {
                out.push_back(static_cast<u8>(acc));
                acc = 0;
                bits = 0;
            }
        }
        skip = 0;
    }
    return out;
}

}  // namespace

/// Compares the first 8 bytes.
bool is_hfe_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 8> sig{};
    in.read(sig.data(), sig.size());
    return in && (std::memcmp(sig.data(), "HXCPICFE", 8) == 0 || std::memcmp(sig.data(), "HXCHFEV3", 8) == 0);
}

/// Reads the fields of the header.
Result<HfeInfo> read_hfe_info(std::span<const u8> file) {
    if (file.size() < kHeaderBytes) {
        return fail(ErrorCode::parse, "The file is too short for an HFE file");
    }
    HfeInfo info;
    if (std::memcmp(file.data(), "HXCHFEV3", 8) == 0) {
        info.version = 3;
    } else if (std::memcmp(file.data(), "HXCPICFE", 8) == 0) {
        info.version = file[8] == 1 ? 2 : 1;
    } else {
        return fail(ErrorCode::parse, "The file has no HFE signature");
    }
    info.tracks = file[9];
    info.sides = file[10];
    info.encoding = static_cast<HfeEncoding>(file[11]);
    info.bitrate_kbps = le16(file.data() + 12);
    info.rpm = le16(file.data() + 14);
    info.interface_mode = file[16];
    if (info.tracks == 0 || info.tracks > kMaxTracks || info.sides == 0 || info.sides > 2) {
        return fail(ErrorCode::parse, "The HFE header has a bad track or side count");
    }
    return info;
}

/// Finds each run of A1h sync marks, then reads the mark and its sector header or data.
std::vector<HfeSector> decode_mfm_track(std::span<const u8> bytes) {
    const Cells cells(bytes);
    SectorPairs pairs(cells, sync_crc());
    u32 reg = 0;
    for (usize i = 0; i < cells.size(); ++i) {
        reg = ((reg << 1U) | cells.at(i)) & 0xFFFFU;
        if (reg != kMfmSync) {
            continue;
        }
        // Skip the other sync marks of the run.
        usize at = i + 1;
        u32 next = 0;
        while (cells.raw16(at, next) && next == kMfmSync) {
            at += 16;
        }
        u8 mark = 0;
        if (!cells.byte(at, mark)) {
            break;
        }
        at += 16;
        if (mark == kIdMark) {
            if (!pairs.header(at, i)) {
                break;
            }
        } else if ((mark == kDataMark || mark == kDeletedMark) && pairs.takes_data(at)) {
            if (!pairs.data(at, mark)) {
                break;
            }
        } else {
            continue;
        }
        i = at - 1;
        reg = 0;
    }
    return pairs.take();
}

/// Tries the cells as they are, then every second cell, because many HFE files store FM at two times its cell rate.
std::vector<HfeSector> decode_fm_track(std::span<const u8> bytes) {
    auto sectors = decode_fm_cells(bytes);
    for (u32 phase = 0; phase < 2 && sectors.empty(); ++phase) {
        sectors = decode_fm_cells(every_second_cell(bytes, phase));
        for (auto& s : sectors) {
            s.cell = s.cell * 2 + phase;
        }
    }
    return sectors;
}

namespace {

/// Decodes one track side in the encoding of the file. An unknown encoding can be MFM or Amiga MFM.
std::vector<HfeSector> decode_side(std::span<const u8> cells, HfeEncoding encoding, u32 side) {
    if (encoding == HfeEncoding::isoibm_fm) {
        return decode_fm_track(cells);
    }
    auto sectors = encoding == HfeEncoding::amiga_mfm ? std::vector<HfeSector>{} : decode_mfm_track(cells);
    if (!sectors.empty() || encoding == HfeEncoding::isoibm_mfm) {
        return sectors;
    }
    // An Amiga track: the sector header gives the cylinder, the side of the file gives the head.
    for (auto& a : decode_amiga_mfm_track(cells, cells.size() * 8)) {
        HfeSector h;
        h.cylinder = a.track / 2;
        h.head = side;
        h.sector = a.sector;
        h.size = static_cast<u32>(a.data.size());
        h.header_ok = a.header_ok;
        h.data_ok = a.data_ok;
        h.data = std::move(a.data);
        sectors.push_back(std::move(h));
    }
    return sectors;
}

/// Tells if the reader decodes an encoding.
bool readable(HfeEncoding encoding) noexcept {
    return encoding == HfeEncoding::isoibm_mfm || encoding == HfeEncoding::isoibm_fm ||
           encoding == HfeEncoding::amiga_mfm || encoding == HfeEncoding::unknown;
}

}  // namespace

/// Splits each track into its two sides, decodes them and places the good sectors.
Result<HfeDisk> decode_hfe(std::span<const u8> file) {
    auto info = read_hfe_info(file);
    if (!info.ok()) {
        return info.error();
    }
    HfeDisk disk;
    disk.info = info.value();
    if (!readable(disk.info.encoding)) {
        return fail(
            ErrorCode::unsupported,
            "Only HFE files of ISO/IBM MFM or FM tracks or Amiga MFM tracks (or of an unknown encoding) are read");
    }
    const usize lut = usize{le16(file.data() + 0x12)} * kBlockBytes;
    if (lut + usize{disk.info.tracks} * 4 > file.size()) {
        return fail(ErrorCode::parse, "The track table of the HFE file is past its end");
    }
    std::vector<std::vector<HfeSector>> decoded;  // Track by track, side by side.
    for (u32 t = 0; t < disk.info.tracks; ++t) {
        const usize offset = usize{le16(file.data() + lut + 4 * t)} * kBlockBytes;
        const usize length = le16(file.data() + lut + 4 * t + 2);
        if (offset + length > file.size() || offset < kHeaderBytes) {
            return fail(ErrorCode::parse, "A track of the HFE file is past its end");
        }
        for (u32 side = 0; side < disk.info.sides; ++side) {
            std::vector<u8> bytes;
            bytes.reserve(length / 2);
            for (usize block = 0; block < length; block += kBlockBytes) {
                const usize from = offset + block + side * kSideBytes;
                const usize n = std::min(kSideBytes, (length - block) / 2);
                bytes.insert(bytes.end(), file.begin() + static_cast<std::ptrdiff_t>(from),
                             file.begin() + static_cast<std::ptrdiff_t>(from + n));
            }
            if (disk.info.version == 3) {
                bytes = strip_v3_opcodes(bytes);
            }
            decoded.push_back(decode_side(bytes, disk.info.encoding, side));
        }
    }
    std::vector<detail::GridSector> good;
    for (usize i = 0; i < decoded.size(); ++i) {
        const auto track = static_cast<u32>(i / disk.info.sides);
        const auto side = static_cast<u32>(i % disk.info.sides);
        for (const auto& s : decoded[i]) {
            if (!s.header_ok || !s.data_ok) {
                disk.bad_sectors.push_back(s);
            } else if (s.sector <= 255) {
                good.push_back({track, side, s.sector, s.data});
            }
        }
    }
    auto grid = detail::lay_out_sectors(good, disk.info.tracks);
    if (!grid) {
        return fail(ErrorCode::parse, "The HFE file has no readable sector");
    }
    disk.cylinders = disk.info.tracks;
    disk.heads = grid->heads;
    disk.first_sector = grid->first_sector;
    disk.sectors_per_track = grid->sectors_per_track;
    disk.sector_size = grid->sector_size;
    disk.missing = grid->missing;
    disk.image = std::move(grid->image);
    return disk;
}

/// Reads the whole file, decodes it and keeps the image in memory.
Result<std::unique_ptr<BlockSource>> open_hfe_source(const std::filesystem::path& file) {
    auto bytes = read_whole_file(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto disk = decode_hfe(bytes.value());
    if (!disk.ok()) {
        return disk.error();
    }
    const u32 block = disk.value().sector_size % 512 == 0 ? 512 : disk.value().sector_size;
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(disk.value().image), block));
}

}  // namespace dc::fs
