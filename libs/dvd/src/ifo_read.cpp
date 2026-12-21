// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/ifo.hpp>

#include "bytes.hpp"

#include <cstring>
#include <string>

namespace dc::dvd {
namespace {

using detail::get16;
using detail::get32;

/// The sector size of the IFO files.
constexpr usize kSector = 2048;
/// The size of the PGC header.
constexpr usize kPgcHeader = 0xec;
/// The size of one cell playback entry.
constexpr usize kCellEntry = 24;

/// Tells if count bytes from offset are in the bytes.
bool inside(const std::vector<u8>& b, usize offset, usize count) noexcept {
    return offset <= b.size() && count <= b.size() - offset;
}

/// Gives the error of a table that is outside the file.
Error outside(const std::string& table) {
    return Error{ErrorCode::parse, "The " + table + " table is outside the IFO file"};
}

/// Reads a BCD time hh:mm:ss:ff as a number of frames at the frame rate of its last byte (11: 30 fps, else 25 fps).
s64 bcd_frames(const u8* p) noexcept {
    /// Gives the value of two BCD digits.
    auto digits = [](u8 v) { return static_cast<s64>((v >> 4) * 10 + (v & 0x0f)); };
    const s64 rate = (p[3] & 0xc0) == 0xc0 ? 30 : 25;
    return ((digits(p[0]) * 60 + digits(p[1])) * 60 + digits(p[2])) * rate + digits(static_cast<u8>(p[3] & 0x3f));
}

/// Reads the video attributes: the standard in bits 5-4 of the first byte (1: PAL) and the shape in bits 3-2
/// (3: 16:9).
IfoVideo read_video(const u8* p) noexcept {
    IfoVideo v;
    v.ntsc = ((p[0] >> 4) & 0x03) != 1;
    v.widescreen = ((p[0] >> 2) & 0x03) == 3;
    return v;
}

/// Gives the table at the sector of a pointer in the header, or 0 when the pointer is 0.
usize table_at(const std::vector<u8>& b, usize pointer) noexcept {
    return static_cast<usize>(get32(b.data() + pointer)) * kSector;
}

/// Reads a PGC table: the count, then an entry (category and offset from the table) for each PGC.
Result<std::vector<IfoPgc>> read_pgc_table(const std::vector<u8>& b, usize table, const std::string& name) {
    if (!inside(b, table, 8)) {
        return outside(name);
    }
    const u32 count = get16(b.data() + table);
    if (!inside(b, table + 8, 8 * static_cast<usize>(count))) {
        return outside(name);
    }
    std::vector<IfoPgc> pgcs;
    for (u32 i = 0; i < count; ++i) {
        const u8* e = b.data() + table + 8 + 8 * static_cast<usize>(i);
        auto pgc = read_pgc(b, table + get32(e + 4));
        if (!pgc.ok()) {
            return pgc.error();
        }
        pgc.value().category = get32(e);
        pgcs.push_back(std::move(pgc).value());
    }
    return pgcs;
}

/// Reads the menus of the first language unit of a menu PGC table (VMGM_PGCI_UT or VTSM_PGCI_UT).
Result<std::vector<IfoPgc>> read_menu_table(const std::vector<u8>& b, usize table, const std::string& name) {
    if (!inside(b, table, 16)) {
        return outside(name);
    }
    if (get16(b.data() + table) == 0) {
        return std::vector<IfoPgc>{};
    }
    return read_pgc_table(b, table + get32(b.data() + table + 12), name);
}

/// Reads a cell address table: the entries up to its end address.
Result<std::vector<IfoCellAddress>> read_cell_addresses(const std::vector<u8>& b, usize table,
                                                        const std::string& name) {
    if (!inside(b, table, 8)) {
        return outside(name);
    }
    const usize end = table + get32(b.data() + table + 4) + 1;
    if (end < table + 8 || end > b.size()) {
        return outside(name);
    }
    std::vector<IfoCellAddress> cells;
    for (usize p = table + 8; p + 12 <= end; p += 12) {
        const u8* e = b.data() + p;
        cells.push_back({static_cast<u16>(get16(e)), e[2], get32(e + 4), get32(e + 8)});
    }
    return cells;
}

/// Reads a VOBU address map: the sectors up to its end address.
Result<std::vector<u32>> read_vobu_map(const std::vector<u8>& b, usize table, const std::string& name) {
    if (!inside(b, table, 4)) {
        return outside(name);
    }
    const usize end = table + get32(b.data() + table) + 1;
    if (end < table + 4 || end > b.size()) {
        return outside(name);
    }
    std::vector<u32> vobus;
    for (usize p = table + 4; p + 4 <= end; p += 4) {
        vobus.push_back(get32(b.data() + p));
    }
    return vobus;
}

/// Reads the commands of the command table of a PGC.
bool read_commands(const std::vector<u8>& b, usize table, IfoPgc& pgc) {
    if (!inside(b, table, 8)) {
        return false;
    }
    const usize counts[3] = {get16(b.data() + table), get16(b.data() + table + 2), get16(b.data() + table + 4)};
    if (!inside(b, table + 8, 8 * (counts[0] + counts[1] + counts[2]))) {
        return false;
    }
    usize p = table + 8;
    for (usize k = 0; k < 3; ++k) {
        auto& list = k == 0 ? pgc.pre : (k == 1 ? pgc.post : pgc.cell_commands);
        for (usize i = 0; i < counts[k]; ++i, p += 8) {
            vm::Command c;
            std::memcpy(c.bytes.data(), b.data() + p, 8);
            list.push_back(c);
        }
    }
    return true;
}

}  // namespace

/// Reads the header, the commands, the program map, the cell playback table and the cell positions.
Result<IfoPgc> read_pgc(const std::vector<u8>& b, usize offset) {
    if (!inside(b, offset, kPgcHeader)) {
        return outside("PGC");
    }
    const u8* h = b.data() + offset;
    IfoPgc pgc;
    const usize programs = h[2];
    const usize cells = h[3];
    pgc.audio = (h[0x0c] & 0x80) != 0;
    pgc.subpicture = (h[0x1c] & 0x80) != 0;
    pgc.next = static_cast<u16>(get16(h + 0x9c));
    pgc.previous = static_cast<u16>(get16(h + 0x9e));
    pgc.go_up = static_cast<u16>(get16(h + 0xa0));
    pgc.still = h[0xa2];
    for (usize i = 0; i < 16; ++i) {
        pgc.palette[i] = get32(h + 0xa4 + 4 * i);
    }
    if (const u32 commands = get16(h + 0xe4); commands != 0 && !read_commands(b, offset + commands, pgc)) {
        return outside("PGC command");
    }
    if (const u32 map = get16(h + 0xe6); map != 0 && programs > 0) {
        if (!inside(b, offset + map, programs)) {
            return outside("program map");
        }
        pgc.programs.assign(b.begin() + static_cast<std::ptrdiff_t>(offset + map),
                            b.begin() + static_cast<std::ptrdiff_t>(offset + map + programs));
    }
    const u32 playback = get16(h + 0xe8);
    const u32 positions = get16(h + 0xea);
    if (cells > 0 && playback != 0 && positions != 0) {
        if (!inside(b, offset + playback, kCellEntry * cells) || !inside(b, offset + positions, 4 * cells)) {
            return outside("cell");
        }
        for (usize i = 0; i < cells; ++i) {
            const u8* e = b.data() + offset + playback + kCellEntry * i;
            const u8* q = b.data() + offset + positions + 4 * i;
            IfoCell c;
            c.stc_discontinuity = (e[0] & 0x02) != 0;
            c.still = e[2];
            c.frames = bcd_frames(e + 4);
            c.first_sector = get32(e + 8);
            c.last_vobu_sector = get32(e + 0x10);
            c.last_sector = get32(e + 0x14);
            c.vob_id = static_cast<u16>(get16(q));
            c.cell_id = q[3];
            pgc.cells.push_back(c);
        }
    }
    return pgc;
}

/// Checks the name, then reads VMGI_MAT, the first-play PGC, TT_SRPT and VMGM_PGCI_UT with VMGM_C_ADT.
Result<VideoManagerRead> read_video_manager_ifo(const std::vector<u8>& b) {
    if (!inside(b, 0, 0x400) || std::memcmp(b.data(), "DVDVIDEO-VMG", 12) != 0) {
        return fail(ErrorCode::parse, "The file is not a video manager IFO (VIDEO_TS.IFO)");
    }
    VideoManagerRead out;
    out.title_sets = static_cast<u16>(get16(b.data() + 0x3e));
    const char* provider = reinterpret_cast<const char*>(b.data() + 0x40);
    out.vmg.provider.assign(provider, strnlen(provider, 32));
    out.vmg.video = read_video(b.data() + 0x100);
    if (const u32 fp = get32(b.data() + 0x84); fp != 0) {
        auto pgc = read_pgc(b, fp);
        if (!pgc.ok()) {
            return pgc.error();
        }
        out.vmg.first_play = std::move(pgc).value();
    }
    const usize tt = table_at(b, 0xc4);
    if (tt == 0 || !inside(b, tt, 8)) {
        return outside("title");
    }
    const u32 titles = get16(b.data() + tt);
    if (!inside(b, tt + 8, 12 * static_cast<usize>(titles))) {
        return outside("title");
    }
    for (u32 i = 0; i < titles; ++i) {
        const u8* e = b.data() + tt + 8 + 12 * static_cast<usize>(i);
        IfoTitle t;
        t.commands = (e[0] & 0x14) != 0;
        t.chapters = static_cast<u16>(get16(e + 2));
        t.title_set = e[6];
        t.title_set_title = e[7];
        t.title_set_sector = get32(e + 8);
        out.vmg.titles.push_back(t);
    }
    if (const usize menus = table_at(b, 0xc8); menus != 0) {
        auto pgcs = read_menu_table(b, menus, "menu PGC");
        if (!pgcs.ok()) {
            return pgcs.error();
        }
        out.menu_pgcs = std::move(pgcs).value();
    }
    if (const usize cells = table_at(b, 0xd8); cells != 0) {
        auto addresses = read_cell_addresses(b, cells, "menu cell address");
        if (!addresses.ok()) {
            return addresses.error();
        }
        out.menu_cells = std::move(addresses).value();
    }
    return out;
}

/// Checks the name, then reads VTSI_MAT and each table that its pointers give.
Result<TitleSetIfo> read_title_set_ifo(const std::vector<u8>& b) {
    if (!inside(b, 0, 0x3d8) || std::memcmp(b.data(), "DVDVIDEO-VTS", 12) != 0) {
        return fail(ErrorCode::parse, "The file is not a title set IFO (VTS_nn_0.IFO)");
    }
    TitleSetIfo vts;
    vts.video = read_video(b.data() + 0x200);
    vts.menu_audio = get16(b.data() + 0x102) > 0;
    vts.menu_subpicture = get16(b.data() + 0x154) > 0;

    const usize ptt = table_at(b, 0xc8);
    if (ptt == 0 || !inside(b, ptt, 8)) {
        return outside("chapter");
    }
    const u32 titles = get16(b.data() + ptt);
    const usize ptt_end = ptt + get32(b.data() + ptt + 4) + 1;
    if (!inside(b, ptt + 8, 4 * static_cast<usize>(titles)) || ptt_end > b.size()) {
        return outside("chapter");
    }
    for (u32 i = 0; i < titles; ++i) {
        const usize start = ptt + get32(b.data() + ptt + 8 + 4 * static_cast<usize>(i));
        const usize end = i + 1 < titles ? ptt + get32(b.data() + ptt + 8 + 4 * static_cast<usize>(i + 1)) : ptt_end;
        if (start > end || end > b.size()) {
            return outside("chapter");
        }
        std::vector<std::array<u16, 2>> chapters;
        for (usize p = start; p + 4 <= end; p += 4) {
            chapters.push_back({static_cast<u16>(get16(b.data() + p)), static_cast<u16>(get16(b.data() + p + 2))});
        }
        vts.chapters.push_back(std::move(chapters));
    }

    const usize pgci = table_at(b, 0xcc);
    if (pgci == 0) {
        return outside("title PGC");
    }
    auto title_pgcs = read_pgc_table(b, pgci, "title PGC");
    if (!title_pgcs.ok()) {
        return title_pgcs.error();
    }
    vts.title_pgcs = std::move(title_pgcs).value();

    if (const usize menus = table_at(b, 0xd0); menus != 0) {
        auto pgcs = read_menu_table(b, menus, "menu PGC");
        if (!pgcs.ok()) {
            return pgcs.error();
        }
        vts.menu_pgcs = std::move(pgcs).value();
    }

    if (const usize tmap = table_at(b, 0xd4); tmap != 0 && inside(b, tmap, 8)) {
        const u32 maps = get16(b.data() + tmap);
        for (u32 i = 0; i < maps && inside(b, tmap + 8 + 4 * static_cast<usize>(i), 4); ++i) {
            const usize m = tmap + get32(b.data() + tmap + 8 + 4 * static_cast<usize>(i));
            if (!inside(b, m, 4)) {
                break;
            }
            vts.time_unit = b[m];
            const u32 n = get16(b.data() + m + 2);
            std::vector<u32> entries;
            for (u32 k = 0; k < n && inside(b, m + 4 + 4 * static_cast<usize>(k), 4); ++k) {
                entries.push_back(get32(b.data() + m + 4 + 4 * static_cast<usize>(k)));
            }
            vts.time_maps.push_back(std::move(entries));
        }
    }

    /// Reads a cell address table and a VOBU map at their pointers, when the pointers are set.
    auto read_vobs = [&b](usize cells_pointer, usize map_pointer, std::vector<IfoCellAddress>& cells,
                          std::vector<u32>& vobus, const std::string& name) -> Result<void> {
        if (const usize at = table_at(b, cells_pointer); at != 0) {
            auto addresses = read_cell_addresses(b, at, name + " cell address");
            if (!addresses.ok()) {
                return addresses.error();
            }
            cells = std::move(addresses).value();
        }
        if (const usize at = table_at(b, map_pointer); at != 0) {
            auto map = read_vobu_map(b, at, name + " VOBU map");
            if (!map.ok()) {
                return map.error();
            }
            vobus = std::move(map).value();
        }
        return {};
    };
    if (auto ok = read_vobs(0xd8, 0xdc, vts.menu_cells, vts.menu_vobus, "menu"); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = read_vobs(0xe0, 0xe4, vts.title_cells, vts.title_vobus, "title"); !ok.ok()) {
        return ok.error();
    }

    const u32 ifo = get32(b.data() + 0x1c) + 1;
    const u32 last = get32(b.data() + 0x0c);
    const u32 menu_start = get32(b.data() + 0xc0);
    const u32 title_start = get32(b.data() + 0xc4);
    vts.menu_vob_sectors = menu_start != 0 && title_start > menu_start ? title_start - menu_start : 0;
    vts.title_vob_sectors = last + 1 > title_start + ifo ? last + 1 - title_start - ifo : 0;
    return vts;
}

}  // namespace dc::dvd
