// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The commands of the DVD-Video virtual machine (Dub milestone 7, step 6). A command is 8 bytes. The PGCs of the
/// IFO files keep commands before and after the PGC, and each menu button keeps one command in its NAV packs. The
/// encoding follows the public command table of the DVD-Video information pages (dvd.sourceforge.net, vmi.html):
/// byte 0 bits 7-5 are the type, bit 4 the immediate flag and bits 3-0 the set operation; byte 1 bit 7 is the
/// immediate compare flag, bits 6-4 the compare operation and bits 3-0 the command; bytes 2 to 7 are the operands.

#include <deckcast/base/types.hpp>

#include <array>
#include <string>

namespace dc::dvd::vm {

/// One command of 8 bytes.
struct Command {
    std::array<u8, 8> bytes{};  ///< The bytes in disc order.
    /// Compares the bytes.
    friend bool operator==(const Command&, const Command&) = default;
};

/// The menus that JumpSS and CallSS can go to.
enum class MenuId : u8 {
    title = 2,       ///< The title menu (VMGM).
    root = 3,        ///< The root menu of a title set.
    subpicture = 4,  ///< The sub-picture menu.
    audio = 5,       ///< The audio menu.
    angle = 6,       ///< The angle menu.
    chapter = 7,     ///< The chapter (PTT) menu.
};

/// The compare operations.
enum class Compare : u8 {
    bit_and = 1,     ///< Bits in common (&).
    equal = 2,       ///< ==
    not_equal = 3,   ///< !=
    greater_eq = 4,  ///< >=
    greater = 5,     ///< >
    less_eq = 6,     ///< <=
    less = 7,        ///< <
};

/// The set operations of SetGPRM (byte 0 bits 3-0).
enum class SetOp : u8 {
    mov = 1,       ///< =
    swap = 2,      ///< <->
    add = 3,       ///< +=
    sub = 4,       ///< -=
    mul = 5,       ///< *=
    div = 6,       ///< /=
    mod = 7,       ///< %=
    rnd = 8,       ///< A random number from 1 to the value.
    bit_and = 9,   ///< &=
    bit_or = 10,   ///< |=
    bit_xor = 11,  ///< ^=
};

/// Gives the operand byte of a system register (SPRM 0 to 23): 0x80 + the number. A GPRM is its number (0 to 15).
[[nodiscard]] constexpr u8 sprm(u8 number) noexcept {
    return static_cast<u8>(0x80 | number);
}

/// The link codes of LinkSIns (the link to a part of the PGC).
enum class LinkSub : u8 {
    top_cell = 0x01,   ///< The first cell.
    next_cell = 0x02,  ///< The next cell.
    prev_cell = 0x03,  ///< The previous cell.
    top_pg = 0x05,     ///< The first program.
    next_pg = 0x06,    ///< The next program.
    prev_pg = 0x07,    ///< The previous program.
    top_pgc = 0x09,    ///< The start of this PGC.
    next_pgc = 0x0a,   ///< The next PGC.
    prev_pgc = 0x0b,   ///< The previous PGC.
    goup_pgc = 0x0c,   ///< The go-up PGC.
    tail_pgc = 0x0d,   ///< The post commands of this PGC.
    resume = 0x10,     ///< Resume (RSM).
};

/// Does nothing.
[[nodiscard]] Command nop() noexcept;
/// Goes to a line (from 1) of the command list.
[[nodiscard]] Command go_to(u8 line) noexcept;
/// Goes to a line when GPRM reg compared with an immediate value is true.
[[nodiscard]] Command go_to_if(u8 reg, Compare compare, u16 value, u8 line) noexcept;
/// Goes to a line when a register (a GPRM, or sprm()) compared with another register is true.
[[nodiscard]] Command go_to_if_register(u8 reg, Compare compare, u8 other, u8 line) noexcept;
/// Stops the command list.
[[nodiscard]] Command break_commands() noexcept;
/// Starts a PGC of the same domain (menus or titles).
[[nodiscard]] Command link_pgcn(u16 pgcn) noexcept;
/// Starts a PGC when GPRM reg compared with an immediate value is true.
[[nodiscard]] Command link_pgcn_if(u8 reg, Compare compare, u16 value, u16 pgcn) noexcept;
/// Links to a part of this PGC, and selects a button (0: keep the button).
[[nodiscard]] Command link_sub(LinkSub sub, u8 button = 0) noexcept;
/// Stops playback.
[[nodiscard]] Command exit() noexcept;
/// Plays a title of the disc (from 1).
[[nodiscard]] Command jump_tt(u8 ttn) noexcept;
/// Plays a title (from 1) of this title set.
[[nodiscard]] Command jump_vts_tt(u8 ttn) noexcept;
/// Plays a title (from 1) of this title set from a chapter (from 1).
[[nodiscard]] Command jump_vts_ptt(u8 ttn, u16 pttn) noexcept;
/// Goes to the first-play PGC.
[[nodiscard]] Command jump_ss_first_play() noexcept;
/// Goes to a menu of a title set, from the first play or the video manager.
[[nodiscard]] Command jump_ss_vtsm(u8 vts, u8 ttn, MenuId menu) noexcept;
/// Goes to a menu of this title set from a title. The title resumes at the cell (from 1; 0: the start) after RSM.
[[nodiscard]] Command call_ss_vtsm(MenuId menu, u8 resume_cell = 1) noexcept;
/// Sets GPRM reg to an immediate value.
[[nodiscard]] Command set_gprm(u8 reg, u16 value) noexcept;
/// Changes GPRM reg with a set operation and an immediate value.
[[nodiscard]] Command set_gprm(u8 reg, SetOp op, u16 value) noexcept;
/// Changes GPRM reg with a set operation and a register (a GPRM, or sprm()).
[[nodiscard]] Command set_gprm_register(u8 reg, SetOp op, u8 source) noexcept;
/// Selects a button (from 1) of the menu.
[[nodiscard]] Command set_highlight_button(u8 button) noexcept;

/// Writes a command as text for logs and tests, for example "LinkPGCN 3".
[[nodiscard]] std::string to_string(const Command& command);

}  // namespace dc::dvd::vm
