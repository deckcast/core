// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small HFE writer for the tests and benchmarks. It writes ISO/IBM MFM tracks from a flat image: a gap, then for
/// each sector the sync, the sector header with its CRC, a gap, the sync, the data with its CRC and a gap. It can
/// write HFEv1 or HFEv3 (with index, bit rate and no-operation opcodes in the stream), and it can damage the data CRC
/// of one sector. It can also write FM tracks, with each cell one or two times wide. It is not a full HFE writer: it
/// writes only what the tests need.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// The geometry and the options of a test HFE file.
struct HfeLayout {
    u32 cylinders{80};            ///< The tracks.
    u32 heads{2};                 ///< The sides.
    u32 sectors{9};               ///< The sectors on each track side.
    u32 size_code{2};             ///< N of the sector header: the sector has 128 << N bytes.
    u32 first_sector{1};          ///< The number of the first sector of a track.
    int version{1};               ///< 1 or 3.
    bool reverse_opcodes{false};  ///< Write the HFEv3 opcodes with their bits in reverse order.
    u32 bad_cylinder{~0U};        ///< The cylinder of the sector with a bad data CRC, or none.
    u32 bad_sector{0};            ///< The sector number with a bad data CRC.
    bool fm{false};               ///< Write FM tracks, as an 8-inch disk of single density has.
    bool wide_cells{false};       ///< Write an empty cell before each FM cell: the file has two times the cell rate.
};

/// Adds bytes to a CRC-16/CCITT (polynomial 1021h).
inline u16 hfe_crc(u16 crc, const u8* data, usize size) {
    for (usize i = 0; i < size; ++i) {
        crc = static_cast<u16>(crc ^ (u32{data[i]} << 8));
        for (int k = 0; k < 8; ++k) {
            crc = static_cast<u16>((crc & 0x8000U) != 0 ? (u32{crc} << 1) ^ 0x1021U : u32{crc} << 1);
        }
    }
    return crc;
}

/// Collects the bit cells of one track side, least significant bit first in each byte.
class HfeCells {
public:
    /// Adds one cell.
    void cell(u32 bit) {
        if (count_ % 8 == 0) {
            bytes_.push_back(0);
        }
        bytes_.back() = static_cast<u8>(bytes_.back() | ((bit & 1U) << (count_ % 8)));
        ++count_;
    }

    /// Adds 16 cells as they are, the most significant first (the A1h sync is 4489h).
    void raw16(u16 cells) {
        for (int k = 15; k >= 0; --k) {
            cell(static_cast<u32>(cells >> k));
        }
        last_ = cells & 1U;
    }

    /// Adds one data byte in MFM: each bit gives a clock cell and a data cell.
    void byte(u8 value) {
        for (int k = 7; k >= 0; --k) {
            const u32 bit = (u32{value} >> k) & 1U;
            cell(last_ == 0 && bit == 0 ? 1U : 0U);
            cell(bit);
            last_ = bit;
        }
    }

    /// Adds one FM cell. wide puts an empty cell before it.
    void fm_cell(u32 bit, bool wide) {
        if (wide) {
            cell(0);
        }
        cell(bit);
    }

    /// Adds one byte in FM: each bit gives a clock cell and a data cell. clock has the clock cells, FFh for data.
    void fm_byte(u8 value, bool wide, u8 clock = 0xFF) {
        for (int k = 7; k >= 0; --k) {
            fm_cell(u32{clock} >> k, wide);
            fm_cell(u32{value} >> k, wide);
        }
    }

    /// Adds a whole byte that is not cell data (an HFEv3 opcode). The cells must be at a byte boundary.
    void opcode(u8 value) {
        bytes_.push_back(value);
        count_ += 8;
    }

    /// Gives the bytes.
    [[nodiscard]] const std::vector<u8>& bytes() const { return bytes_; }

private:
    std::vector<u8> bytes_;
    usize count_{0};
    u32 last_{0};
};

/// Reverses the bit order of a byte.
inline u8 hfe_reverse(u8 b) {
    u8 r = 0;
    for (u32 k = 0; k < 8; ++k) {
        r = static_cast<u8>(r | (((u32{b} >> k) & 1U) << (7U - k)));
    }
    return r;
}

/// Writes the MFM cells of one track side.
inline std::vector<u8> hfe_track(const HfeLayout& layout, const std::vector<u8>& image, u32 cylinder, u32 head) {
    const u32 size = 128U << layout.size_code;
    HfeCells cells;
    /// Writes an opcode in the bit order of the layout.
    const auto op = [&](u8 value) { cells.opcode(layout.reverse_opcodes ? hfe_reverse(value) : value); };
    if (layout.version == 3) {
        op(0xF1);
        op(0xF2);
        op(layout.reverse_opcodes ? hfe_reverse(0x40) : 0x40);
    }
    for (int i = 0; i < 40; ++i) {
        cells.byte(0x4E);
    }
    for (u32 s = 0; s < layout.sectors; ++s) {
        const u32 number = layout.first_sector + s;
        for (int i = 0; i < 12; ++i) {
            cells.byte(0x00);
        }
        const u8 header[8] = {0xA1,
                              0xA1,
                              0xA1,
                              0xFE,
                              static_cast<u8>(cylinder),
                              static_cast<u8>(head),
                              static_cast<u8>(number),
                              static_cast<u8>(layout.size_code)};
        const u16 hcrc = hfe_crc(0xFFFF, header, sizeof header);
        for (int i = 0; i < 3; ++i) {
            cells.raw16(0x4489);
        }
        for (usize i = 3; i < sizeof header; ++i) {
            cells.byte(header[i]);
        }
        cells.byte(static_cast<u8>(hcrc >> 8));
        cells.byte(static_cast<u8>(hcrc));
        for (int i = 0; i < 22; ++i) {
            cells.byte(0x4E);
        }
        if (layout.version == 3 && s % 2 == 1) {
            // The cells are at a byte boundary here: 2 + 8 bytes of MFM per data byte.
            op(0xF0);
        }
        for (int i = 0; i < 12; ++i) {
            cells.byte(0x00);
        }
        std::vector<u8> data = {0xA1, 0xA1, 0xA1, 0xFB};
        const usize at = ((usize{cylinder} * layout.heads + head) * layout.sectors + s) * size;
        data.insert(data.end(), image.begin() + static_cast<std::ptrdiff_t>(at),
                    image.begin() + static_cast<std::ptrdiff_t>(at + size));
        u16 dcrc = hfe_crc(0xFFFF, data.data(), data.size());
        if (cylinder == layout.bad_cylinder && number == layout.bad_sector) {
            dcrc = static_cast<u16>(dcrc ^ 0x5555U);
        }
        for (int i = 0; i < 3; ++i) {
            cells.raw16(0x4489);
        }
        for (usize i = 3; i < data.size(); ++i) {
            cells.byte(data[i]);
        }
        cells.byte(static_cast<u8>(dcrc >> 8));
        cells.byte(static_cast<u8>(dcrc));
        for (int i = 0; i < 54; ++i) {
            cells.byte(0x4E);
        }
    }
    return cells.bytes();
}

/// Writes the FM cells of one track side: the address marks have the clock C7h.
inline std::vector<u8> hfe_fm_track(const HfeLayout& layout, const std::vector<u8>& image, u32 cylinder, u32 head) {
    const u32 size = 128U << layout.size_code;
    HfeCells cells;
    /// Writes a count of equal bytes.
    const auto fill = [&](int count, u8 value) {
        for (int i = 0; i < count; ++i) {
            cells.fm_byte(value, layout.wide_cells);
        }
    };
    /// Writes a field: 6 zeros, the address mark, the bytes and their CRC. damage makes the CRC wrong.
    const auto field = [&](std::vector<u8> bytes, bool damage) {
        fill(6, 0x00);
        const auto crc = static_cast<u16>(hfe_crc(0xFFFF, bytes.data(), bytes.size()) ^ (damage ? 0x5555U : 0U));
        cells.fm_byte(bytes[0], layout.wide_cells, 0xC7);
        for (usize i = 1; i < bytes.size(); ++i) {
            cells.fm_byte(bytes[i], layout.wide_cells);
        }
        cells.fm_byte(static_cast<u8>(crc >> 8), layout.wide_cells);
        cells.fm_byte(static_cast<u8>(crc), layout.wide_cells);
    };
    fill(40, 0xFF);
    for (u32 s = 0; s < layout.sectors; ++s) {
        const u32 number = layout.first_sector + s;
        field({0xFE, static_cast<u8>(cylinder), static_cast<u8>(head), static_cast<u8>(number),
               static_cast<u8>(layout.size_code)},
              false);
        fill(11, 0xFF);
        std::vector<u8> data = {0xFB};
        const usize at = ((usize{cylinder} * layout.heads + head) * layout.sectors + s) * size;
        data.insert(data.end(), image.begin() + static_cast<std::ptrdiff_t>(at),
                    image.begin() + static_cast<std::ptrdiff_t>(at + size));
        field(std::move(data), cylinder == layout.bad_cylinder && number == layout.bad_sector);
        fill(27, 0xFF);
    }
    return cells.bytes();
}

/// Writes an HFE file of a flat image (cylinder by cylinder, side by side, lowest sector first).
inline std::vector<u8> build_hfe(const HfeLayout& layout, const std::vector<u8>& image) {
    std::vector<u8> file(1024, 0xFF);
    std::memcpy(file.data(), layout.version == 3 ? "HXCHFEV3" : "HXCPICFE", 8);
    file[8] = 0;
    file[9] = static_cast<u8>(layout.cylinders);
    file[10] = static_cast<u8>(layout.heads);
    file[11] = layout.fm ? 2 : 0;  // ISO/IBM FM or MFM
    file[12] = 250 & 0xFF;
    file[13] = 0;
    file[14] = 0;
    file[15] = 0;
    file[16] = 0x07;  // generic Shugart
    file[17] = 1;
    file[18] = 1;  // The track list is in block 1.
    file[19] = 0;
    for (u32 c = 0; c < layout.cylinders; ++c) {
        std::vector<u8> sides[2];
        for (u32 h = 0; h < layout.heads; ++h) {
            sides[h] = layout.fm ? hfe_fm_track(layout, image, c, h) : hfe_track(layout, image, c, h);
        }
        const usize side_bytes = std::max(sides[0].size(), sides[1].size());
        for (auto& side : sides) {
            side.resize(side_bytes, 0xAA);
        }
        const usize offset = file.size();
        const usize blocks = (side_bytes + 255) / 256;
        file.resize(offset + blocks * 512, 0);
        for (usize b = 0; b < blocks; ++b) {
            for (u32 h = 0; h < 2; ++h) {
                for (usize i = 0; i < 256 && b * 256 + i < side_bytes; ++i) {
                    file[offset + b * 512 + h * 256 + i] = sides[h][b * 256 + i];
                }
            }
        }
        const usize length = side_bytes * 2;
        file[512 + c * 4] = static_cast<u8>(offset / 512);
        file[512 + c * 4 + 1] = static_cast<u8>((offset / 512) >> 8);
        file[512 + c * 4 + 2] = static_cast<u8>(length);
        file[512 + c * 4 + 3] = static_cast<u8>(length >> 8);
    }
    return file;
}

}  // namespace dc::fs::test
