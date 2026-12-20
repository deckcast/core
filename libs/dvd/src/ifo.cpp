// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/ifo.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dc::dvd {
namespace {

using detail::append16;
using detail::append32;
using detail::put16;
using detail::put32;

/// The sector size of the IFO files.
constexpr usize kSector = 2048;
/// The size of the PGC header.
constexpr usize kPgcHeader = 0xec;
/// The size of the title set header (VTSI_MAT).
constexpr usize kVtsiMat = 0x3d8;
/// The version of the files: 1.1.
constexpr u32 kVersion = 0x0011;

/// Pads bytes with zeros to a whole number of sectors.
void pad_to_sector(std::vector<u8>& bytes) {
    bytes.resize((bytes.size() + kSector - 1) / kSector * kSector, 0);
}

/// Gives the two video attribute bytes: MPEG-2, the standard, the shape and 720 pixels.
u32 video_attributes(const IfoVideo& v) {
    u32 b0 = 0x40;  // MPEG-2.
    if (!v.ntsc) {
        b0 |= 0x10;
    }
    if (v.widescreen) {
        b0 |= 0x0c | 0x02;  // 16:9, and no automatic pan and scan (the video has no pan vectors).
    }
    return b0 << 8;
}

/// Writes the attributes of one AC-3 stream at 48 kHz in stereo.
void put_audio_attributes(u8* p) {
    p[0] = 0x00;  // AC-3, no language.
    p[1] = 0x01;  // 48 kHz, 2 channels.
}

/// Writes a PGC table: the count, the end address, an 8-byte entry (category and offset) for each PGC, then the PGCs.
std::vector<u8> pgc_table(const std::vector<IfoPgc>& pgcs, bool ntsc) {
    std::vector<u8> out;
    append16(out, static_cast<u32>(pgcs.size()));
    append16(out, 0);
    append32(out, 0);  // End address, set below.
    std::vector<std::vector<u8>> bodies;
    for (const auto& p : pgcs) {
        bodies.push_back(write_pgc(p, ntsc));
    }
    u32 offset = static_cast<u32>(8 + 8 * pgcs.size());
    for (usize i = 0; i < pgcs.size(); ++i) {
        append32(out, pgcs[i].category);
        append32(out, offset);
        offset += static_cast<u32>(bodies[i].size());
    }
    for (const auto& b : bodies) {
        out.insert(out.end(), b.begin(), b.end());
    }
    put32(out.data() + 4, static_cast<u32>(out.size() - 1));
    return out;
}

/// Writes a cell address table.
std::vector<u8> cell_address_table(const std::vector<IfoCellAddress>& cells) {
    std::vector<u8> out;
    u16 vobs = 0;
    for (const auto& c : cells) {
        vobs = std::max(vobs, c.vob_id);
    }
    append16(out, vobs);
    append16(out, 0);
    append32(out, static_cast<u32>(8 + 12 * cells.size() - 1));
    for (const auto& c : cells) {
        append16(out, c.vob_id);
        out.push_back(c.cell_id);
        out.push_back(0);
        append32(out, c.first_sector);
        append32(out, c.last_sector);
    }
    return out;
}

/// Writes a VOBU address map.
std::vector<u8> vobu_map(const std::vector<u32>& vobus) {
    std::vector<u8> out;
    append32(out, static_cast<u32>(4 + 4 * vobus.size() - 1));
    for (const u32 v : vobus) {
        append32(out, v);
    }
    return out;
}

/// Places tables on sectors after a header of a size: each table starts on a new sector and its sector number goes
/// into the header at its pointer offset. A pointer offset of 0 skips the table.
class SectorLayout {
public:
    /// Starts the file with a header that fills its own sectors.
    explicit SectorLayout(usize header_size) : file_(header_size, 0) { pad_to_sector(file_); }
    /// Gives the file.
    std::vector<u8>& file() noexcept { return file_; }
    /// Adds a table on the next sector and writes its sector into the header.
    void add(usize pointer, const std::vector<u8>& table) {
        put32(file_.data() + pointer, static_cast<u32>(file_.size() / kSector));
        file_.insert(file_.end(), table.begin(), table.end());
        pad_to_sector(file_);
    }

private:
    std::vector<u8> file_;
};

}  // namespace

/// Divides the size by the sector size.
u32 ifo_sectors(const std::vector<u8>& ifo) noexcept {
    return static_cast<u32>((ifo.size() + kSector - 1) / kSector);
}

/// Uses the BT.601 matrix for 8-bit studio range.
u32 palette_entry(u8 r, u8 g, u8 b) noexcept {
    const double rr = r;
    const double gg = g;
    const double bb = b;
    /// Rounds and keeps a value in the range of a byte.
    auto clamp8 = [](double v) { return static_cast<u32>(std::clamp(std::lround(v), 0L, 255L)); };
    const u32 y = clamp8(16.0 + (65.738 * rr + 129.057 * gg + 25.064 * bb) / 256.0);
    const u32 cb = clamp8(128.0 + (-37.945 * rr - 74.494 * gg + 112.439 * bb) / 256.0);
    const u32 cr = clamp8(128.0 + (112.439 * rr - 94.154 * gg - 18.285 * bb) / 256.0);
    return (y << 16) | (cr << 8) | cb;
}

/// Writes the header, the command table, the program map, the cell playback table and the cell positions.
std::vector<u8> write_pgc(const IfoPgc& pgc, bool ntsc) {
    std::vector<u8> out(kPgcHeader, 0);
    s64 frames = 0;
    for (const auto& c : pgc.cells) {
        frames += c.frames;
    }
    out[2] = static_cast<u8>(pgc.programs.size());
    out[3] = static_cast<u8>(pgc.cells.size());
    detail::put_bcd_time(out.data() + 4, frames, ntsc);
    if (pgc.audio) {
        put16(out.data() + 0x0c, 0x8000);  // Stream 0 is available (AC-3 sub-stream 0x80).
    }
    if (pgc.subpicture) {
        put32(out.data() + 0x1c, 0x80000000U);  // Stream 0 for all display modes.
    }
    put16(out.data() + 0x9c, pgc.next);
    put16(out.data() + 0x9e, pgc.previous);
    put16(out.data() + 0xa0, pgc.go_up);
    out[0xa2] = pgc.still;
    for (usize i = 0; i < 16; ++i) {
        put32(out.data() + 0xa4 + 4 * i, pgc.palette[i]);
    }
    const usize commands = pgc.pre.size() + pgc.post.size() + pgc.cell_commands.size();
    if (commands > 0) {
        put16(out.data() + 0xe4, static_cast<u32>(out.size()));
        append16(out, static_cast<u32>(pgc.pre.size()));
        append16(out, static_cast<u32>(pgc.post.size()));
        append16(out, static_cast<u32>(pgc.cell_commands.size()));
        append16(out, static_cast<u32>(8 + 8 * commands - 1));
        for (const auto* list : {&pgc.pre, &pgc.post, &pgc.cell_commands}) {
            for (const auto& c : *list) {
                out.insert(out.end(), c.bytes.begin(), c.bytes.end());
            }
        }
    }
    if (!pgc.programs.empty()) {
        put16(out.data() + 0xe6, static_cast<u32>(out.size()));
        out.insert(out.end(), pgc.programs.begin(), pgc.programs.end());
        if (out.size() % 2 != 0) {
            out.push_back(0);
        }
    }
    if (!pgc.cells.empty()) {
        put16(out.data() + 0xe8, static_cast<u32>(out.size()));
        for (const auto& c : pgc.cells) {
            std::array<u8, 24> e{};
            e[0] = c.stc_discontinuity ? 0x02 : 0x00;
            e[2] = c.still;
            detail::put_bcd_time(e.data() + 4, c.frames, ntsc);
            put32(e.data() + 8, c.first_sector);
            put32(e.data() + 0x10, c.last_vobu_sector);
            put32(e.data() + 0x14, c.last_sector);
            out.insert(out.end(), e.begin(), e.end());
        }
        put16(out.data() + 0xea, static_cast<u32>(out.size()));
        for (const auto& c : pgc.cells) {
            append16(out, c.vob_id);
            out.push_back(0);
            out.push_back(c.cell_id);
        }
    }
    return out;
}

/// Writes VTSI_MAT, then the tables, each on its own sector.
std::vector<u8> write_title_set_ifo(const TitleSetIfo& vts) {
    SectorLayout layout(kVtsiMat);
    auto& f = layout.file();
    std::memcpy(f.data(), "DVDVIDEO-VTS", 12);
    put16(f.data() + 0x20, kVersion);
    put32(f.data() + 0x80, static_cast<u32>(kVtsiMat - 1));
    const u32 attributes = video_attributes(vts.video);
    put16(f.data() + 0x100, attributes);
    if (vts.menu_audio) {
        put16(f.data() + 0x102, 1);
        put_audio_attributes(f.data() + 0x104);
    }
    if (vts.menu_subpicture) {
        put16(f.data() + 0x154, 1);
    }
    put16(f.data() + 0x200, attributes);
    put16(f.data() + 0x202, 1);
    put_audio_attributes(f.data() + 0x204);

    // VTS_PTT_SRPT: an offset for each title, then the chapters of each title.
    std::vector<u8> ptt;
    append16(ptt, static_cast<u32>(vts.chapters.size()));
    append16(ptt, 0);
    append32(ptt, 0);
    u32 offset = static_cast<u32>(8 + 4 * vts.chapters.size());
    for (const auto& title : vts.chapters) {
        append32(ptt, offset);
        offset += static_cast<u32>(4 * title.size());
    }
    for (const auto& title : vts.chapters) {
        for (const auto& c : title) {
            append16(ptt, c[0]);
            append16(ptt, c[1]);
        }
    }
    put32(ptt.data() + 4, static_cast<u32>(ptt.size() - 1));
    layout.add(0xc8, ptt);

    layout.add(0xcc, pgc_table(vts.title_pgcs, vts.video.ntsc));

    if (!vts.menu_pgcs.empty()) {
        // VTSM_PGCI_UT: one language unit (English) with the root menu.
        auto lu = pgc_table(vts.menu_pgcs, vts.video.ntsc);
        std::vector<u8> ut;
        append16(ut, 1);
        append16(ut, 0);
        append32(ut, static_cast<u32>(16 + lu.size() - 1));
        ut.push_back('e');
        ut.push_back('n');
        ut.push_back(0);
        ut.push_back(0x80);  // A root menu exists.
        append32(ut, 16);
        ut.insert(ut.end(), lu.begin(), lu.end());
        layout.add(0xd0, ut);
    }

    // VTS_TMAPTI: one time map for each title PGC.
    std::vector<u8> tmap;
    append16(tmap, static_cast<u32>(vts.title_pgcs.size()));
    append16(tmap, 0);
    append32(tmap, 0);
    offset = static_cast<u32>(8 + 4 * vts.title_pgcs.size());
    for (usize i = 0; i < vts.title_pgcs.size(); ++i) {
        append32(tmap, offset);
        const usize n = i < vts.time_maps.size() ? vts.time_maps[i].size() : 0;
        offset += static_cast<u32>(4 + 4 * n);
    }
    for (usize i = 0; i < vts.title_pgcs.size(); ++i) {
        const usize n = i < vts.time_maps.size() ? vts.time_maps[i].size() : 0;
        tmap.push_back(vts.time_unit);
        tmap.push_back(0);
        append16(tmap, static_cast<u32>(n));
        for (usize k = 0; k < n; ++k) {
            append32(tmap, vts.time_maps[i][k]);
        }
    }
    put32(tmap.data() + 4, static_cast<u32>(tmap.size() - 1));
    layout.add(0xd4, tmap);

    if (!vts.menu_pgcs.empty()) {
        layout.add(0xd8, cell_address_table(vts.menu_cells));
        layout.add(0xdc, vobu_map(vts.menu_vobus));
    }
    layout.add(0xe0, cell_address_table(vts.title_cells));
    layout.add(0xe4, vobu_map(vts.title_vobus));

    const u32 sectors = static_cast<u32>(f.size() / kSector);
    put32(f.data() + 0x1c, sectors - 1);
    put32(f.data() + 0x0c, 2 * sectors + vts.menu_vob_sectors + vts.title_vob_sectors - 1);
    put32(f.data() + 0xc0, vts.menu_vob_sectors > 0 ? sectors : 0);
    put32(f.data() + 0xc4, sectors + vts.menu_vob_sectors);
    return std::move(f);
}

/// Writes VMGI_MAT with the first-play PGC in the first sector, then TT_SRPT and VMG_VTS_ATRT.
std::vector<u8> write_video_manager_ifo(const VideoManagerIfo& vmg, const std::vector<std::vector<u8>>& title_sets) {
    const auto fp = write_pgc(vmg.first_play, vmg.video.ntsc);
    SectorLayout layout(0x400 + fp.size());
    auto& f = layout.file();
    std::memcpy(f.data(), "DVDVIDEO-VMG", 12);
    put16(f.data() + 0x20, kVersion);
    put16(f.data() + 0x26, 1);  // Volumes.
    put16(f.data() + 0x28, 1);  // This volume.
    f[0x2a] = 1;                // Side.
    put16(f.data() + 0x3e, static_cast<u32>(title_sets.size()));
    std::memcpy(f.data() + 0x40, vmg.provider.data(), std::min<usize>(vmg.provider.size(), 32));
    // The last byte of VMGI_MAT, with the first-play PGC after it.
    put32(f.data() + 0x80, static_cast<u32>(0x400 + fp.size() - 1));
    put32(f.data() + 0x84, 0x400);
    put16(f.data() + 0x100, video_attributes(vmg.video));
    std::memcpy(f.data() + 0x400, fp.data(), fp.size());

    std::vector<u8> tt;
    append16(tt, static_cast<u32>(vmg.titles.size()));
    append16(tt, 0);
    append32(tt, static_cast<u32>(8 + 12 * vmg.titles.size() - 1));
    for (const auto& t : vmg.titles) {
        tt.push_back(t.commands ? 0x14 : 0x00);  // Jump, link and call commands in the pre and post commands.
        tt.push_back(1);                         // One angle.
        append16(tt, t.chapters);
        append16(tt, 0);  // Parental mask.
        tt.push_back(t.title_set);
        tt.push_back(t.title_set_title);
        append32(tt, t.title_set_sector);
    }
    layout.add(0xc4, tt);

    std::vector<u8> atrt;
    append16(atrt, static_cast<u32>(title_sets.size()));
    append16(atrt, 0);
    append32(atrt, 0);
    constexpr u32 kAttributes = 0x300;
    for (usize i = 0; i < title_sets.size(); ++i) {
        append32(atrt, static_cast<u32>(8 + 4 * title_sets.size() + i * (8 + kAttributes)));
    }
    for (const auto& ifo : title_sets) {
        append32(atrt, 8 + kAttributes - 1);
        append32(atrt, ifo.size() >= 0x26 ? detail::get32(ifo.data() + 0x22) : 0);
        for (u32 k = 0; k < kAttributes; ++k) {
            atrt.push_back(0x100 + k < ifo.size() ? ifo[0x100 + k] : 0);
        }
    }
    put32(atrt.data() + 4, static_cast<u32>(atrt.size() - 1));
    layout.add(0xd0, atrt);

    const u32 sectors = static_cast<u32>(f.size() / kSector);
    put32(f.data() + 0x1c, sectors - 1);
    put32(f.data() + 0x0c, 2 * sectors - 1);
    return std::move(f);
}

}  // namespace dc::dvd
