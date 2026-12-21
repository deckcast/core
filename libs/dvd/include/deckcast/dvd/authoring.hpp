// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The authoring of a DVD-Video folder (Dub milestone 7, step 6). It puts the encoded titles and menu pages of a
/// project into VIDEO_TS: VIDEO_TS.IFO and .BUP, VTS_01_0.IFO and .BUP, VTS_01_0.VOB (the menus) and VTS_01_1.VOB and
/// on (the titles, in pieces of at most 1 GiB), and an empty AUDIO_TS folder. The plan of the mechanics sheet of the
/// dub-re-dvda reference design is used: one title set; menu PGC 1 is a router that goes to the menu page whose
/// number is in GPRM 0, else to the first menu; each menu page is a PGC that stores its own number in GPRM 0; a
/// title ends with CallSS to the root menu, so playback goes back to the calling menu. Buttons use LinkPGCN for
/// menus and pages, JumpVTS_TT for titles and playlists and JumpVTS_PTT for chapters. Chapters become cells at the
/// first VOBU at or after the chapter time. The buttons are drawn as a sub-picture (fill 1, a 2-pixel edge 2) and
/// the highlight colours come from the colour sets of the project.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/dvd/subpicture.hpp>
#include <deckcast/dvd/vm.hpp>
#include <deckcast/dvd/vob.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <vector>

namespace dc::dvd {

/// The encoded video of one menu page (an MPEG-2 program stream with NAV packs, as dc_media writes it).
struct AuthorPage {
    u64 menu{0};                   ///< The id of the menu.
    u32 page{0};                   ///< The page, from 0.
    std::filesystem::path stream;  ///< The stream file.
    bool moving{false};            ///< The stream moves or has music: a loop plays it again, not holds its end.
};

/// The encoded video of one title.
struct AuthorTitle {
    u64 title{0};                  ///< The id of the title.
    std::filesystem::path stream;  ///< The stream file.
};

/// The streams that go on the disc.
struct AuthorInput {
    std::vector<AuthorPage> pages;    ///< One stream for each page of each menu.
    std::vector<AuthorTitle> titles;  ///< One stream for each title.
};

/// The result of an authoring.
struct AuthorReport {
    std::vector<std::filesystem::path> files;  ///< The files written, in disc order.
    u64 sectors{0};                            ///< The sectors of all files.
    usize menu_pgcs{0};                        ///< The menu PGCs (the router, the pages and the scripts).
    usize title_pgcs{0};                       ///< The title PGCs (titles and playlists).
};

/// Gets the progress of an authoring: the sectors done and the sectors in all.
using AuthorProgress = std::function<void(u64 done, u64 total)>;

/// The largest VOB file in sectors: 1 GiB less one sector (524,287 sectors of 2048 bytes).
inline constexpr u32 kMaxVobSectors = 524287;

/// The command of a link from a menu page. pgcn gives the menu PGC of a menu and page; ttn the title number of a
/// title or playlist id; pttn the chapter number of a chapter id. self is the PGC of the page.
struct LinkContext {
    std::function<u16(u64 menu, u32 page)> pgcn;      ///< The PGC of a menu page, or 0.
    std::function<u8(u64 id)> ttn;                    ///< The title number of a title or playlist, or 0.
    std::function<u16(u64 title, u64 chapter)> pttn;  ///< The chapter number (from 1) of a chapter, or 0.
    u16 self{0};                                      ///< The PGC of the page (menus) or 0 (titles).
    u16 parent{0};                                    ///< The PGC of the parent menu page.
    u16 previous_page{0};                             ///< The PGC of the page before, or 0.
    u16 next_page{0};                                 ///< The PGC of the page after, or 0.
    std::function<u16(u64 script)> script;            ///< The menu PGC of a script, or 0.
};

/// The GPRM that keeps the menu page to return to.
inline constexpr u8 kPageRegister = 0;
/// The GPRM that keeps the PGC of the script that a title end action or the first play runs (through the router).
inline constexpr u8 kScriptPgcRegister = 1;

/// Gives the GPRM of a script register: r0 to r13 are GPRM 2 to 15.
[[nodiscard]] constexpr u8 script_gprm(u8 reg) noexcept {
    return static_cast<u8>(reg + 2);
}

/// Gives the VM commands of the commands of a script (milestone 7, step 8). Each command becomes one VM command: an
/// assignment a SetGPRM, a jump its link. A jump with a condition becomes "if (...) Goto" to its link after the body.
/// at_end runs when no jump runs: LinkPGCN 1 (the router) in the PGC of a script, Break in a start script.
/// first_line is the line number (from 1) of the first command, for a body after other commands.
[[nodiscard]] std::vector<vm::Command> script_commands(const std::vector<ScriptCommand>& commands,
                                                       const LinkContext& context, const vm::Command& at_end,
                                                       u8 first_line = 1);

/// Gives the commands of a link from a menu button or a menu end action (menu domain).
[[nodiscard]] std::vector<vm::Command> menu_link_commands(const Link& link, const LinkContext& context);

/// Gives the commands of a title end action (title domain). Menus are reached through the root menu router.
[[nodiscard]] std::vector<vm::Command> title_end_commands(const Link& link, const LinkContext& context);

/// The sub-picture and the highlight of one menu page.
struct PageHighlight {
    SubpictureImage image{720, 480};  ///< The buttons: fill 1, edge 2.
    SubpictureColors colors;          ///< The colours of the buttons when they are not selected.
    Highlight highlight;              ///< The buttons, their neighbours, commands and colours.
    std::array<u32, 16> palette{};    ///< The palette: 4 entries for each colour set.
};

/// Makes the sub-picture and the highlight of a page. The commands come from menu_link_commands().
[[nodiscard]] PageHighlight page_highlight(const Project& project, const Menu& menu, u32 page,
                                           const LinkContext& context);

/// Authors the VIDEO_TS and AUDIO_TS folders in folder. Fails when a stream is missing or is not a DVD stream, or when
/// a file cannot be written. cancel stops it with ErrorCode::conflict.
[[nodiscard]] Result<AuthorReport> author_video_ts(const Project& project, const AuthorInput& input,
                                                   const std::filesystem::path& folder,
                                                   const AuthorProgress& progress = {},
                                                   const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dvd
