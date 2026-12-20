// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/vm.hpp>

#include <cstdio>

namespace dc::dvd::vm {
namespace {

/// Makes a command from its 8 bytes.
constexpr Command make(u8 b0, u8 b1, u8 b2 = 0, u8 b3 = 0, u8 b4 = 0, u8 b5 = 0, u8 b6 = 0, u8 b7 = 0) noexcept {
    return Command{{b0, b1, b2, b3, b4, b5, b6, b7}};
}

/// Gives the high byte of a 16-bit value.
constexpr u8 hi(u16 v) noexcept {
    return static_cast<u8>(v >> 8);
}

/// Gives the low byte of a 16-bit value.
constexpr u8 lo(u16 v) noexcept {
    return static_cast<u8>(v & 0xff);
}

/// The first byte of the link commands (type 1).
constexpr u8 kLink = 0x20;
/// The first byte of the jump and call commands (type 1 with the direct bit).
constexpr u8 kJump = 0x30;
/// Byte 1 bit 7: the compare is with an immediate value.
constexpr u8 kCompareImmediate = 0x80;

}  // namespace

/// Type 0, command 0.
Command nop() noexcept {
    return make(0x00, 0x00);
}

/// Type 0, command 1: the line in byte 7.
Command go_to(u8 line) noexcept {
    return make(0x00, 0x01, 0, 0, 0, 0, 0, line);
}

/// Type 0, command 1 with an immediate compare: the register in byte 3, the value in bytes 4-5.
Command go_to_if(u8 reg, Compare compare, u16 value, u8 line) noexcept {
    return make(0x00, static_cast<u8>(kCompareImmediate | (static_cast<u8>(compare) << 4) | 0x01), 0, reg, hi(value),
                lo(value), 0, line);
}

/// Type 0, command 1 with a register compare: the first register in byte 3, the second in byte 5.
Command go_to_if_register(u8 reg, Compare compare, u8 other, u8 line) noexcept {
    return make(0x00, static_cast<u8>((static_cast<u8>(compare) << 4) | 0x01), 0, reg, 0, other, 0, line);
}

/// Type 0, command 2.
Command break_commands() noexcept {
    return make(0x00, 0x02);
}

/// Type 1, command 4: the PGC number in bytes 6-7.
Command link_pgcn(u16 pgcn) noexcept {
    return make(kLink, 0x04, 0, 0, 0, 0, hi(pgcn), lo(pgcn));
}

/// Type 1, command 4 with an immediate compare: the register in byte 3, the value in bytes 4-5.
Command link_pgcn_if(u8 reg, Compare compare, u16 value, u16 pgcn) noexcept {
    return make(kLink, static_cast<u8>(kCompareImmediate | (static_cast<u8>(compare) << 4) | 0x04), 0, reg, hi(value),
                lo(value), hi(pgcn), lo(pgcn));
}

/// Type 1, command 1: the button in byte 6 bits 7-2, the link code in byte 7 bits 4-0.
Command link_sub(LinkSub sub, u8 button) noexcept {
    return make(kLink, 0x01, 0, 0, 0, 0, static_cast<u8>(button << 2), static_cast<u8>(sub));
}

/// Jump group, command 1.
Command exit() noexcept {
    return make(kJump, 0x01);
}

/// Jump group, command 2: the title in byte 5.
Command jump_tt(u8 ttn) noexcept {
    return make(kJump, 0x02, 0, 0, 0, ttn);
}

/// Jump group, command 3: the title in byte 5.
Command jump_vts_tt(u8 ttn) noexcept {
    return make(kJump, 0x03, 0, 0, 0, ttn);
}

/// Jump group, command 5: the chapter in the low 10 bits of bytes 2-3, the title in byte 5.
Command jump_vts_ptt(u8 ttn, u16 pttn) noexcept {
    return make(kJump, 0x05, static_cast<u8>((pttn >> 8) & 0x03), lo(pttn), 0, ttn);
}

/// Jump group, command 6 with the selector 0 in byte 5 bits 7-6.
Command jump_ss_first_play() noexcept {
    return make(kJump, 0x06);
}

/// Jump group, command 6 with the selector 2: the title in byte 3, the title set in byte 4, the menu in byte 5.
Command jump_ss_vtsm(u8 vts, u8 ttn, MenuId menu) noexcept {
    return make(kJump, 0x06, 0, ttn, vts, static_cast<u8>(0x80 | static_cast<u8>(menu)));
}

/// Jump group, command 8 with the selector 2: the resume cell in byte 4, the menu in byte 5.
Command call_ss_vtsm(MenuId menu, u8 resume_cell) noexcept {
    return make(kJump, 0x08, 0, 0, resume_cell, static_cast<u8>(0x80 | static_cast<u8>(menu)));
}

/// Type 3 with the immediate flag and set operation 1 (mov): the register in byte 3, the value in bytes 4-5.
Command set_gprm(u8 reg, u16 value) noexcept {
    return make(0x71, 0x00, 0, static_cast<u8>(reg & 0x0f), hi(value), lo(value));
}

/// Type 3 with the immediate flag and the set operation: the register in byte 3, the value in bytes 4-5.
Command set_gprm(u8 reg, SetOp op, u16 value) noexcept {
    return make(static_cast<u8>(0x70 | static_cast<u8>(op)), 0x00, 0, static_cast<u8>(reg & 0x0f), hi(value),
                lo(value));
}

/// Type 3 without the immediate flag: the register in byte 3, the source register in byte 5.
Command set_gprm_register(u8 reg, SetOp op, u8 source) noexcept {
    return make(static_cast<u8>(0x60 | static_cast<u8>(op)), 0x00, 0, static_cast<u8>(reg & 0x0f), 0, source);
}

/// Type 2 with the immediate flag and operation 6 (SetHL_BTNN): the button × 1024 in bytes 4-5.
Command set_highlight_button(u8 button) noexcept {
    const auto value = static_cast<u16>(button << 10);
    return make(0x56, 0x00, 0, 0, hi(value), lo(value));
}

/// Names the commands that this file makes, and gives the bytes in hexadecimal for other commands.
std::string to_string(const Command& c) {
    const auto& b = c.bytes;
    const unsigned u16_67 = (static_cast<unsigned>(b[6]) << 8) | b[7];
    const unsigned u16_45 = (static_cast<unsigned>(b[4]) << 8) | b[5];
    char text[96];
    if (b == nop().bytes) {
        return "NOP";
    }
    if (b[0] == kLink && b[1] == 0x04) {
        std::snprintf(text, sizeof text, "LinkPGCN %u", u16_67);
    } else if (b[0] == kLink && (b[1] & 0x8f) == 0x84) {
        std::snprintf(text, sizeof text, "if (GPRM%u cmp%u %u) LinkPGCN %u", b[3], (b[1] >> 4) & 7, u16_45, u16_67);
    } else if (b[0] == kLink && b[1] == 0x01) {
        std::snprintf(text, sizeof text, "LinkSIns %u button %u", b[7] & 0x1f, b[6] >> 2);
    } else if (b[0] == kJump && b[1] == 0x01) {
        return "Exit";
    } else if (b[0] == kJump && b[1] == 0x02) {
        std::snprintf(text, sizeof text, "JumpTT %u", b[5]);
    } else if (b[0] == kJump && b[1] == 0x03) {
        std::snprintf(text, sizeof text, "JumpVTS_TT %u", b[5]);
    } else if (b[0] == kJump && b[1] == 0x05) {
        std::snprintf(text, sizeof text, "JumpVTS_PTT %u %u", b[5], ((b[2] & 3U) << 8) | b[3]);
    } else if (b[0] == kJump && b[1] == 0x06) {
        std::snprintf(text, sizeof text, "JumpSS %u vts %u ttn %u menu %u", b[5] >> 6, b[4], b[3], b[5] & 0x0f);
    } else if (b[0] == kJump && b[1] == 0x08) {
        std::snprintf(text, sizeof text, "CallSS %u menu %u resume %u", b[5] >> 6, b[5] & 0x0f, b[4]);
    } else if ((b[0] & 0xe0) == 0x60 && b[1] == 0x00 && (b[0] & 0x0f) >= 1 && (b[0] & 0x0f) <= 11) {
        static constexpr const char* kOps[] = {"", "=", "<->", "+=", "-=", "*=", "/=", "%=", "= rnd", "&=", "|=", "^="};
        const char* op = kOps[b[0] & 0x0f];
        if ((b[0] & 0x10) != 0) {
            std::snprintf(text, sizeof text, "GPRM%u %s %u", b[3] & 0x0f, op, u16_45);
        } else {
            std::snprintf(text, sizeof text, "GPRM%u %s %s%u", b[3] & 0x0f, op, b[5] >= 0x80 ? "SPRM" : "GPRM",
                          b[5] & 0x7f);
        }
    } else if (b[0] == 0x56) {
        std::snprintf(text, sizeof text, "SetHL_BTNN %u", u16_45 >> 10);
    } else if (b[0] == 0x00 && (b[1] & 0x0f) == 0x01) {
        const char* left = b[3] >= 0x80 ? "SPRM" : "GPRM";
        if ((b[1] & 0x70) != 0 && (b[1] & 0x80) == 0) {
            std::snprintf(text, sizeof text, "if (%s%u cmp%u %s%u) Goto %u", left, b[3] & 0x7f, (b[1] >> 4) & 7,
                          b[5] >= 0x80 ? "SPRM" : "GPRM", b[5] & 0x7f, b[7]);
        } else if ((b[1] & 0x70) != 0) {
            std::snprintf(text, sizeof text, "if (%s%u cmp%u %u) Goto %u", left, b[3] & 0x7f, (b[1] >> 4) & 7, u16_45,
                          b[7]);
        } else {
            std::snprintf(text, sizeof text, "Goto %u", b[7]);
        }
    } else if (b[0] == 0x00 && b[1] == 0x02) {
        return "Break";
    } else {
        std::snprintf(text, sizeof text, "%02x %02x %02x %02x %02x %02x %02x %02x", b[0], b[1], b[2], b[3], b[4], b[5],
                      b[6], b[7]);
    }
    return text;
}

}  // namespace dc::dvd::vm
