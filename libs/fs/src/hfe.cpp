// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/hfe.hpp"

#include "deckcast/fs/amiga_track.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <tuple>

namespace dc::fs {

namespace {

/// The header bytes, the bytes of one track block, and the most tracks of the track table.
constexpr usize kHeaderBytes = 512;
constexpr usize kBlockBytes = 512;
constexpr usize kSideBytes = 256;
constexpr u32 kMaxTracks = 256;
/// The MFM cells of the A1h sync mark with its missing clock bit.
constexpr u32 kMfmSync = 0x4489;
/// The address marks.
constexpr u8 kIdMark = 0xFE;
constexpr u8 kDataMark = 0xFB;
constexpr u8 kDeletedMark = 0xF8;
/// The cells (bits) that a data mark can be after its sector header: the gap of the controllers is much shorter.
constexpr usize kMaxHeaderToData = 16 * 80;
/// The largest sector size code: 128 << 6 = 8192 bytes.
constexpr u8 kMaxSizeCode = 6;

/// Reads a 16-bit value, least significant byte first.
u16 le16(const u8* p) {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Makes the table of the CRC-16/CCITT (polynomial 1021h) for one byte.
constexpr std::array<u16, 256> make_crc_table() {
    std::array<u16, 256> table{};
    for (u32 n = 0; n < 256; ++n) {
        u32 crc = n << 8U;
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 0x8000U) != 0 ? (crc << 1U) ^ 0x1021U : crc << 1U;
        }
        table[n] = static_cast<u16>(crc);
    }
    return table;
}

/// The CRC table.
constexpr std::array<u16, 256> kCrcTable = make_crc_table();

/// Adds bytes to a CRC-16/CCITT (polynomial 1021h, no inversion).
u16 crc_ccitt(u16 crc, std::span<const u8> bytes) {
    for (const u8 b : bytes) {
        crc = static_cast<u16>((u32{crc} << 8U) ^ kCrcTable[((u32{crc} >> 8U) ^ b) & 0xFFU]);
    }
    return crc;
}

/// The CRC of the three A1h sync bytes, the start value of each mark.
u16 sync_crc() {
    static constexpr std::array<u8, 3> kSync{0xA1, 0xA1, 0xA1};
    return crc_ccitt(0xFFFF, kSync);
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
    std::vector<HfeSector> sectors;
    struct Header {
        HfeSector sector;
        usize end{0};
        bool valid{false};
    } header;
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
            std::array<u8, 7> h{};
            h[0] = mark;
            bool ok = true;
            for (usize k = 1; k < h.size() && ok; ++k) {
                ok = cells.byte(at, h[k]);
                at += 16;
            }
            if (!ok) {
                break;
            }
            header.sector = HfeSector{};
            header.sector.cell = i;
            header.sector.cylinder = h[1];
            header.sector.head = h[2];
            header.sector.sector = h[3];
            header.sector.size = 128U << std::min<u8>(h[4], kMaxSizeCode);
            const u16 crc = crc_ccitt(sync_crc(), std::span<const u8>(h).first(5));
            header.sector.header_ok = crc == static_cast<u16>((h[5] << 8U) | h[6]);
            header.end = at;
            header.valid = true;
            i = at - 1;
            reg = 0;
        } else if ((mark == kDataMark || mark == kDeletedMark) && header.valid && at - header.end < kMaxHeaderToData) {
            HfeSector s = header.sector;
            header.valid = false;
            s.deleted = mark == kDeletedMark;
            s.data.resize(s.size);
            bool ok = true;
            for (usize k = 0; k < s.size && ok; ++k) {
                ok = cells.byte(at, s.data[k]);
                at += 16;
            }
            std::array<u8, 2> c{};
            ok = ok && cells.byte(at, c[0]) && cells.byte(at + 16, c[1]);
            if (!ok) {
                break;
            }
            at += 32;
            const std::array<u8, 1> m{mark};
            const u16 crc = crc_ccitt(crc_ccitt(sync_crc(), m), s.data);
            s.data_ok = crc == static_cast<u16>((c[0] << 8U) | c[1]);
            sectors.push_back(std::move(s));
            i = at - 1;
            reg = 0;
        }
    }
    return sectors;
}

/// Splits each track into its two sides, decodes them and places the good sectors.
Result<HfeDisk> decode_hfe(std::span<const u8> file) {
    auto info = read_hfe_info(file);
    if (!info.ok()) {
        return info.error();
    }
    HfeDisk disk;
    disk.info = info.value();
    const bool amiga = disk.info.encoding == HfeEncoding::amiga_mfm;
    if (disk.info.encoding != HfeEncoding::isoibm_mfm && disk.info.encoding != HfeEncoding::unknown && !amiga) {
        return fail(ErrorCode::unsupported,
                    "Only HFE files of ISO/IBM MFM or Amiga MFM tracks (or of an unknown encoding) are read");
    }
    const usize lut = usize{le16(file.data() + 0x12)} * kBlockBytes;
    if (lut + usize{disk.info.tracks} * 4 > file.size()) {
        return fail(ErrorCode::parse, "The track table of the HFE file is past its end");
    }
    std::map<std::tuple<u32, u32, u32>, const HfeSector*> found;
    std::vector<std::vector<HfeSector>> decoded;
    std::map<u32, usize> sizes;
    u32 max_sector = 0;
    u32 min_sector = 255;
    u32 heads = 0;
    std::vector<std::tuple<u32, u32, usize>> places;  // Track, side and index in decoded.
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
            auto sectors = amiga ? std::vector<HfeSector>{} : decode_mfm_track(bytes);
            if (sectors.empty() && disk.info.encoding != HfeEncoding::isoibm_mfm) {
                // An Amiga track: the sector header gives the cylinder, the side of the file gives the head.
                for (auto& a : decode_amiga_mfm_track(bytes, bytes.size() * 8)) {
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
            }
            decoded.push_back(std::move(sectors));
            places.emplace_back(t, side, decoded.size() - 1);
        }
    }
    for (const auto& [t, side, index] : places) {
        for (const auto& s : decoded[index]) {
            if (!s.header_ok || !s.data_ok) {
                disk.bad_sectors.push_back(s);
                continue;
            }
            if (s.sector > 255) {
                continue;
            }
            found.emplace(std::tuple{t, side, s.sector}, &s);
            ++sizes[s.size];
            max_sector = std::max(max_sector, s.sector);
            min_sector = std::min(min_sector, s.sector);
            heads = std::max(heads, side + 1);
        }
    }
    if (found.empty()) {
        return fail(ErrorCode::parse, "The HFE file has no readable MFM sector");
    }
    disk.cylinders = disk.info.tracks;
    disk.heads = heads;
    disk.first_sector = min_sector;
    disk.sectors_per_track = max_sector - min_sector + 1;
    disk.sector_size = static_cast<u32>(std::max_element(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) {
                                            return a.second < b.second;
                                        })->first);
    disk.image.assign(usize{disk.cylinders} * disk.heads * disk.sectors_per_track * disk.sector_size, 0);
    for (u32 t = 0; t < disk.cylinders; ++t) {
        for (u32 h = 0; h < disk.heads; ++h) {
            for (u32 s = min_sector; s <= max_sector; ++s) {
                const auto it = found.find({t, h, s});
                if (it == found.end() || it->second->size != disk.sector_size) {
                    ++disk.missing;
                    continue;
                }
                const usize at =
                    ((usize{t} * disk.heads + h) * disk.sectors_per_track + (s - min_sector)) * disk.sector_size;
                std::copy(it->second->data.begin(), it->second->data.end(),
                          disk.image.begin() + static_cast<std::ptrdiff_t>(at));
            }
        }
    }
    return disk;
}

/// Reads the whole file, decodes it and keeps the image in memory.
Result<std::unique_ptr<BlockSource>> open_hfe_source(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the HFE file");
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto disk = decode_hfe(bytes);
    if (!disk.ok()) {
        return disk.error();
    }
    const u32 block = disk.value().sector_size % 512 == 0 ? 512 : disk.value().sector_size;
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(disk.value().image), block));
}

}  // namespace dc::fs
