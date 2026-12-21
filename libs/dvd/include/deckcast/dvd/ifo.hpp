// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The IFO files of a DVD-Video disc (Dub milestone 7, step 6): VIDEO_TS.IFO (the video manager: the first-play
/// PGC, the title table and the attributes of the title sets) and VTS_01_0.IFO (a title set: the menu and title
/// PGCs, the chapters, the time maps, the cell tables and the VOBU maps). The BUP files are copies of the IFO files.
/// Each table starts on a sector. The layout follows the public IFO pages of the DVD-Video information pages
/// (dvd.sourceforge.net, ifo.html, ifo_vmg.html, ifo_vts.html and pgc.html). All values are big-endian. The read
/// functions read the IFO files of any disc back (step 10), for the import of a VIDEO_TS folder.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/vm.hpp>

#include <array>
#include <string>
#include <vector>

namespace dc::dvd {

/// One cell of a PGC: a part of a VOB between two VOBU boundaries.
struct IfoCell {
    s64 frames{0};                  ///< The playback time in frames.
    u32 first_sector{0};            ///< The first VOBU (NAV pack), from the start of the VOBS.
    u32 last_vobu_sector{0};        ///< The last VOBU.
    u32 last_sector{0};             ///< The last sector of the cell.
    u16 vob_id{1};                  ///< The VOB number.
    u8 cell_id{1};                  ///< The cell number in the VOB.
    u8 still{0};                    ///< The still time after the cell in seconds (255: until a key).
    bool stc_discontinuity{false};  ///< The cell starts a new time base (the first cell of a VOB).
    /// Compares all fields.
    friend bool operator==(const IfoCell&, const IfoCell&) = default;
};

/// A program chain: commands, programs and cells.
struct IfoPgc {
    u32 category{0};                         ///< The PGC category of the PGC table (entry flag, menu type or title).
    std::vector<vm::Command> pre;            ///< The commands before the PGC.
    std::vector<vm::Command> post;           ///< The commands after the PGC.
    std::vector<vm::Command> cell_commands;  ///< The cell commands.
    std::vector<u8> programs;                ///< The entry cell (from 1) of each program.
    std::vector<IfoCell> cells;              ///< The cells.
    std::array<u32, 16> palette{};           ///< The sub-picture palette: 0, Y, Cr, Cb in each entry.
    bool audio{true};                        ///< Audio stream 0 (AC-3) is available.
    bool subpicture{false};                  ///< Sub-picture stream 0 is available.
    u16 next{0};                             ///< The next PGC (0: none).
    u16 previous{0};                         ///< The previous PGC.
    u16 go_up{0};                            ///< The go-up PGC.
    u8 still{0};                             ///< The still time after the PGC in seconds.
    /// Compares all fields.
    friend bool operator==(const IfoPgc&, const IfoPgc&) = default;
};

/// One entry of a cell address table.
struct IfoCellAddress {
    u16 vob_id{1};        ///< The VOB number.
    u8 cell_id{1};        ///< The cell number.
    u32 first_sector{0};  ///< The first sector in the VOBS.
    u32 last_sector{0};   ///< The last sector in the VOBS.
    /// Compares all fields.
    friend bool operator==(const IfoCellAddress&, const IfoCellAddress&) = default;
};

/// The video attributes of the menus or the titles.
struct IfoVideo {
    bool ntsc{true};         ///< NTSC (else PAL).
    bool widescreen{false};  ///< 16:9 (else 4:3).
    /// Compares all fields.
    friend bool operator==(const IfoVideo&, const IfoVideo&) = default;
};

/// What VTS_01_0.IFO holds.
struct TitleSetIfo {
    IfoVideo video;                  ///< The video of the menus and the titles.
    bool menu_audio{true};           ///< The menus have one AC-3 stream.
    bool menu_subpicture{true};      ///< The menus have one sub-picture stream.
    std::vector<IfoPgc> menu_pgcs;   ///< The menu PGCs (the first one is the root menu entry).
    std::vector<IfoPgc> title_pgcs;  ///< The title PGCs, one for each title.
    std::vector<std::vector<std::array<u16, 2>>>
        chapters;                             ///< For each title: the PGC and the program of each chapter.
    std::vector<IfoCellAddress> menu_cells;   ///< The cells of the menu VOBS.
    std::vector<IfoCellAddress> title_cells;  ///< The cells of the title VOBS.
    std::vector<u32> menu_vobus;              ///< The first sector of each VOBU of the menu VOBS.
    std::vector<u32> title_vobus;             ///< The first sector of each VOBU of the title VOBS.
    u8 time_unit{1};                          ///< The step of the time maps in seconds.
    std::vector<std::vector<u32>> time_maps;  ///< For each title PGC: the VOBU at each step.
    u32 menu_vob_sectors{0};                  ///< The sectors of VTS_01_0.VOB.
    u32 title_vob_sectors{0};                 ///< The sectors of VTS_01_1.VOB and the next VOB files together.
};

/// One title of the video manager.
struct IfoTitle {
    u16 chapters{1};          ///< The chapters.
    u8 title_set{1};          ///< The title set (from 1).
    u8 title_set_title{1};    ///< The title in the title set (from 1).
    u32 title_set_sector{0};  ///< The first sector of the title set on the disc.
    bool commands{true};      ///< The title has jump, link or call commands in its pre and post commands.
};

/// What VIDEO_TS.IFO holds.
struct VideoManagerIfo {
    IfoVideo video;                        ///< The video of the (absent) video manager menus.
    IfoPgc first_play;                     ///< The first-play PGC (commands only).
    std::vector<IfoTitle> titles;          ///< The titles of the disc.
    std::string provider{"DECKCAST DUB"};  ///< The provider id (at most 32 characters).
};

/// Gives the size of an IFO file in sectors.
[[nodiscard]] u32 ifo_sectors(const std::vector<u8>& ifo) noexcept;

/// Converts an RGB colour to a palette entry: 0, Y, Cr, Cb (ITU-R BT.601, limited range).
[[nodiscard]] u32 palette_entry(u8 r, u8 g, u8 b) noexcept;

/// Writes the bytes of one PGC.
[[nodiscard]] std::vector<u8> write_pgc(const IfoPgc& pgc, bool ntsc);

/// Writes VTS_01_0.IFO. The size is a whole number of sectors.
[[nodiscard]] std::vector<u8> write_title_set_ifo(const TitleSetIfo& vts);

/// Writes VIDEO_TS.IFO with the attributes of the title sets (each one the bytes of a title set IFO). The size is a
/// whole number of sectors.
[[nodiscard]] std::vector<u8> write_video_manager_ifo(const VideoManagerIfo& vmg,
                                                      const std::vector<std::vector<u8>>& title_sets);

/// What VIDEO_TS.IFO of any disc holds for the import of a disc (milestone 7, step 10).
struct VideoManagerRead {
    VideoManagerIfo vmg;                     ///< The video, the first-play PGC, the titles and the provider.
    u16 title_sets{0};                       ///< The number of title sets.
    std::vector<IfoPgc> menu_pgcs;           ///< The menu PGCs of the first language unit (the title menu), or none.
    std::vector<IfoCellAddress> menu_cells;  ///< The cells of VIDEO_TS.VOB.
};

/// Reads one PGC from the bytes of a PGC table. offset is the start of the PGC in bytes. It fails when a table of
/// the PGC is outside the bytes.
[[nodiscard]] Result<IfoPgc> read_pgc(const std::vector<u8>& bytes, usize offset);

/// Reads VIDEO_TS.IFO (or VIDEO_TS.BUP): the header, the first-play PGC, the title table and the menus of the first
/// language unit. It fails when the bytes are not a video manager IFO or a table is outside the file.
[[nodiscard]] Result<VideoManagerRead> read_video_manager_ifo(const std::vector<u8>& bytes);

/// Reads a title set IFO (VTS_nn_0.IFO or its BUP): the video, the menus of the first language unit, the title PGCs,
/// the chapters, the cell address tables, the VOBU maps and the time maps. menu_vob_sectors is 0 when there is no menu
/// VOB, and title_vob_sectors is the sectors from the title VOB to the end of the title set without the BUP. It fails
/// when the bytes are not a title set IFO or a table is outside the file.
[[nodiscard]] Result<TitleSetIfo> read_title_set_ifo(const std::vector<u8>& bytes);

}  // namespace dc::dvd
