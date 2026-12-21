// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The VOBUs of a DVD-Video program stream and their NAV packs (Dub milestone 7, step 6). The DVD muxer of FFmpeg
/// starts each VOBU (one GOP, at most 1 s) with a NAV pack, but leaves the presentation control information (PCI) and
/// the data search information (DSI) empty. scan_program_stream() reads a stream once and finds the VOBUs, their
/// times, the ends of their reference pictures and their first audio and sub-picture packs. fill_nav_pack() writes
/// the PCI and the DSI of one NAV pack when the authoring knows where the VOBU is on the disc. The byte layout follows
/// the public PCI and DSI pages of the DVD-Video information pages (dvd.sourceforge.net, pci_pkt.html and
/// dsi_pkt.html).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/vm.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <optional>
#include <vector>

namespace dc::dvd {

/// The size of a DVD sector and of a pack.
inline constexpr usize kSectorSize = 2048;

/// One VOBU of a program stream. Sector numbers are from the start of the stream.
struct VobUnit {
    u32 first_sector{0};                  ///< The sector of the NAV pack.
    u32 sectors{0};                       ///< The sectors of the VOBU, NAV pack included.
    s64 scr{0};                           ///< The SCR of the NAV pack (90 kHz).
    s64 start_pts{0};                     ///< The first video presentation time (90 kHz).
    s64 end_pts{0};                       ///< The time after the last video frame (the start of the next VOBU).
    std::array<u32, 3> reference_end{};   ///< The sector of the end of the first three reference pictures, relative.
    std::optional<u32> first_audio;       ///< The first audio pack, relative to the NAV pack.
    std::optional<u32> first_subpicture;  ///< The first sub-picture pack, relative to the NAV pack.
};

/// What a scan finds in a program stream.
struct ProgramStream {
    std::vector<VobUnit> units;  ///< The VOBUs in order.
    u32 sectors{0};              ///< The sectors of the stream.
    u32 mux_rate{0};             ///< The mux rate of the first pack (in units of 50 bytes a second).
    s64 first_pts{0};            ///< The first video presentation time.
    s64 end_pts{0};              ///< The time after the last video frame.
};

/// Reads a program stream of 2048-byte packs with NAV packs. frame_ticks is the time of one frame (3003 or 3600),
/// for the end of the last VOBU. It fails when the file is not a stream of 2048-byte packs or has no NAV pack.
[[nodiscard]] Result<ProgramStream> scan_program_stream(const std::filesystem::path& file, s64 frame_ticks,
                                                        const std::atomic<bool>* cancel = nullptr);

/// The same scan from bytes in memory.
[[nodiscard]] Result<ProgramStream> scan_program_stream(const std::vector<u8>& bytes, s64 frame_ticks);

/// One button of a menu highlight.
struct HighlightButton {
    u16 left{0};                     ///< The left edge in pixels.
    u16 top{0};                      ///< The top edge in pixels.
    u16 right{0};                    ///< The right edge in pixels (included).
    u16 bottom{0};                   ///< The bottom edge in pixels (included).
    u8 color_set{1};                 ///< The colour group: 1 to 3, 0 for none.
    std::array<u8, 4> neighbours{};  ///< The buttons (from 1) for up, down, left and right.
    vm::Command command;             ///< The command of the button.
};

/// The colours of a highlight group: a palette index and a contrast for each pixel code, selected and activated.
struct HighlightColors {
    std::array<u8, 4> selected_color{};     ///< The palette index of codes 0 to 3 when the button is selected.
    std::array<u8, 4> selected_contrast{};  ///< The contrast (0 to 15) of codes 0 to 3 when selected.
    std::array<u8, 4> action_color{};       ///< The palette index of codes 0 to 3 when the button is activated.
    std::array<u8, 4> action_contrast{};    ///< The contrast of codes 0 to 3 when activated.
};

/// The highlight information of a menu VOBU.
struct Highlight {
    s64 start_pts{0};                         ///< The start of the highlight.
    s64 end_pts{0xffffffffLL};                ///< The end of the highlight (0xffffffff: to the end of the still).
    std::array<HighlightColors, 3> groups{};  ///< The three colour groups.
    std::vector<HighlightButton> buttons;     ///< 1 to 36 buttons.
    u8 force_select{0};                       ///< The button to select at the start (0: keep the button number).
};

/// What a NAV pack tells about its VOBU on the disc.
struct NavPackData {
    u32 lbn{0};                           ///< The sector of the NAV pack from the start of the VOBS.
    const VobUnit* unit{nullptr};         ///< The VOBU (times, size, references, first packs).
    s64 cell_start_pts{0};                ///< The start time of the cell, for the cell elapsed time.
    bool ntsc{true};                      ///< The frame rate of the BCD times.
    u16 vob_id{1};                        ///< The VOB number.
    u8 cell_id{1};                        ///< The cell number in the VOB.
    s64 vob_start_pts{0};                 ///< The first video time of the VOB.
    s64 vob_end_pts{0};                   ///< The last video time of the VOB.
    bool last_in_stream{false};           ///< The VOBU ends with the sequence end code.
    std::array<u32, 42> search{};         ///< The VOBU search pointers (see vobu_search_pointers()).
    const Highlight* highlight{nullptr};  ///< The highlight of a menu, or nullptr.
    bool subpicture_stream{false};        ///< The VOB has a sub-picture stream (menus).
};

/// Gives the 42 VOBU search pointers of the DSI for the VOBU at index in a cell (first to last, indexes in units):
/// the next VOBU with video, 19 forward spans from 120 s to 0.5 s, the next and the previous VOBU, 19 backward spans
/// from 0.5 s to 120 s and the previous VOBU with video. Offsets are in sectors. starts gives the sector of each VOBU
/// from the start of the VOBS.
[[nodiscard]] std::array<u32, 42> vobu_search_pointers(const std::vector<VobUnit>& units,
                                                       const std::vector<u32>& starts, usize index, usize cell_first,
                                                       usize cell_last);

/// Writes the PCI and the DSI of a NAV pack. The pack must be a NAV pack of 2048 bytes (as FFmpeg writes it).
[[nodiscard]] Result<void> fill_nav_pack(u8* pack, const NavPackData& data);

/// Reads the highlight of the PCI of a NAV pack of 2048 bytes: the times, the colour groups and the buttons of the
/// first button group. It gives nothing when the pack is not a NAV pack or has no highlight. When the PCI has 2 or 3
/// button groups (for the shapes of the screen), each group is taken to have 36 / groups slots [guess: the public
/// pages do not say].
[[nodiscard]] std::optional<Highlight> read_highlight(const u8* pack);

/// Reads the NAV packs of a cell of a menu VOB, from its first sector to its last sector (from the start of the
/// file), and gives the first highlight. It gives nothing when the cell has no highlight. It fails when the file
/// cannot be read.
[[nodiscard]] Result<std::optional<Highlight>> read_cell_highlight(const std::filesystem::path& vob, u32 first_sector,
                                                                   u32 last_sector);

}  // namespace dc::dvd
