// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/subpicture.hpp>
#include <deckcast/dvd/vm.hpp>

#include <gtest/gtest.h>

namespace dc::dvd {
namespace {

/// Gives the bytes of a command as a vector for compares.
std::array<u8, 8> bytes(const vm::Command& c) {
    return c.bytes;
}

/// Puts the operands of each command in the places of the command table.
TEST(DvdVm, EncodesTheCommands) {
    using A = std::array<u8, 8>;
    EXPECT_EQ(bytes(vm::link_pgcn(2)), (A{0x20, 0x04, 0, 0, 0, 0, 0x00, 0x02}));
    EXPECT_EQ(bytes(vm::link_pgcn_if(0, vm::Compare::equal, 2, 3)), (A{0x20, 0xa4, 0, 0, 0x00, 0x02, 0x00, 0x03}));
    EXPECT_EQ(bytes(vm::jump_vts_tt(1)), (A{0x30, 0x03, 0, 0, 0, 0x01, 0, 0}));
    EXPECT_EQ(bytes(vm::jump_tt(4)), (A{0x30, 0x02, 0, 0, 0, 0x04, 0, 0}));
    EXPECT_EQ(bytes(vm::jump_vts_ptt(2, 0x123)), (A{0x30, 0x05, 0x01, 0x23, 0, 0x02, 0, 0}));
    EXPECT_EQ(bytes(vm::call_ss_vtsm(vm::MenuId::root, 1)), (A{0x30, 0x08, 0, 0, 0x01, 0x83, 0, 0}));
    EXPECT_EQ(bytes(vm::jump_ss_vtsm(1, 1, vm::MenuId::root)), (A{0x30, 0x06, 0, 0x01, 0x01, 0x83, 0, 0}));
    EXPECT_EQ(bytes(vm::set_gprm(0, 3)), (A{0x71, 0x00, 0, 0x00, 0x00, 0x03, 0, 0}));
    EXPECT_EQ(bytes(vm::set_highlight_button(2)), (A{0x56, 0x00, 0, 0, 0x08, 0x00, 0, 0}));
    EXPECT_EQ(bytes(vm::link_sub(vm::LinkSub::top_pgc, 1)), (A{0x20, 0x01, 0, 0, 0, 0, 0x04, 0x09}));
    EXPECT_EQ(bytes(vm::go_to_if(1, vm::Compare::not_equal, 5, 3)), (A{0x00, 0xb1, 0, 0x01, 0x00, 0x05, 0, 0x03}));
    EXPECT_EQ(bytes(vm::exit()), (A{0x30, 0x01, 0, 0, 0, 0, 0, 0}));

    EXPECT_EQ(vm::to_string(vm::link_pgcn(2)), "LinkPGCN 2");
    EXPECT_EQ(vm::to_string(vm::jump_vts_tt(1)), "JumpVTS_TT 1");
    EXPECT_EQ(vm::to_string(vm::set_gprm(0, 3)), "GPRM0 = 3");
    EXPECT_EQ(vm::to_string(vm::nop()), "NOP");
}

/// Puts the set operation in byte 0, the register in byte 3 and the value or the source register after it, and the
/// two registers of a register compare in bytes 3 and 5.
TEST(DvdVm, EncodesSetsAndRegisterCompares) {
    using A = std::array<u8, 8>;
    EXPECT_EQ(bytes(vm::set_gprm(4, vm::SetOp::add, 0x0102)), (A{0x73, 0x00, 0, 0x04, 0x01, 0x02, 0, 0}));
    EXPECT_EQ(bytes(vm::set_gprm(15, vm::SetOp::rnd, 6)), (A{0x78, 0x00, 0, 0x0f, 0x00, 0x06, 0, 0}));
    EXPECT_EQ(bytes(vm::set_gprm_register(2, vm::SetOp::mov, 3)), (A{0x61, 0x00, 0, 0x02, 0, 0x03, 0, 0}));
    EXPECT_EQ(bytes(vm::set_gprm_register(2, vm::SetOp::bit_xor, vm::sprm(8))),
              (A{0x6b, 0x00, 0, 0x02, 0, 0x88, 0, 0}));
    EXPECT_EQ(bytes(vm::go_to_if_register(2, vm::Compare::less, vm::sprm(4), 9)),
              (A{0x00, 0x71, 0, 0x02, 0, 0x84, 0, 0x09}));
    EXPECT_EQ(bytes(vm::go_to_if(vm::sprm(7), vm::Compare::greater_eq, 2, 4)),
              (A{0x00, 0xc1, 0, 0x87, 0x00, 0x02, 0, 0x04}));
    EXPECT_EQ(vm::sprm(23), 0x97);

    EXPECT_EQ(vm::to_string(vm::set_gprm(4, vm::SetOp::add, 3)), "GPRM4 += 3");
    EXPECT_EQ(vm::to_string(vm::set_gprm(4, vm::SetOp::rnd, 6)), "GPRM4 = rnd 6");
    EXPECT_EQ(vm::to_string(vm::set_gprm_register(2, vm::SetOp::mov, vm::sprm(8))), "GPRM2 = SPRM8");
    EXPECT_EQ(vm::to_string(vm::go_to_if_register(2, vm::Compare::less, 3, 9)), "if (GPRM2 cmp7 GPRM3) Goto 9");
    EXPECT_EQ(vm::to_string(vm::go_to_if(vm::sprm(7), vm::Compare::equal, 2, 4)), "if (SPRM7 cmp2 2) Goto 4");
}

/// Codes runs in 4, 8, 12 and 16 bits, ends the line with a fill code and keeps the line on a byte boundary.
TEST(DvdSubpicture, CodesRuns) {
    const std::vector<u8> two_ones{1, 1};
    EXPECT_EQ(encode_subpicture_line(two_ones.data(), 2), (std::vector<u8>{0x00, 0x01}));  // Fill to the end.

    std::vector<u8> line(720, 0);
    for (u32 x = 100; x < 120; ++x) {
        line[x] = 2;
    }
    // 100 × 0 (16 bits), 20 × 2 (12 bits), then 0 to the end (16 bits) and a 4-bit pad.
    const auto coded = encode_subpicture_line(line.data(), 720);
    EXPECT_EQ(coded, (std::vector<u8>{0x01, 0x90, 0x05, 0x20, 0x00, 0x00}));

    std::vector<u8> runs{3, 1, 1, 1, 1, 2, 2, 2, 2, 2, 0};
    // 1 × 3 (4 bits: 0111), 4 × 1 (8 bits: 00010001), 5 × 2 (8 bits: 00010110), fill 0 (16 bits), pad.
    EXPECT_EQ(encode_subpicture_line(runs.data(), static_cast<u32>(runs.size())),
              (std::vector<u8>{0x71, 0x11, 0x60, 0x00, 0x00}));
}

/// Writes the header, the fields and the control sequence of a unit, and splits a large unit into packs.
TEST(DvdSubpicture, MakesUnitsAndPacks) {
    SubpictureImage image(720, 480);
    image.fill(100, 100, 300, 140, 1);
    image.frame(100, 100, 300, 140, 2, 2);
    SubpictureColors colors{{0, 1, 2, 3}, {0, 15, 15, 15}};
    const auto unit = encode_subpicture(image, colors);
    ASSERT_GT(unit.size(), 4U);
    EXPECT_EQ((unit[0] << 8) | unit[1], static_cast<int>(unit.size()));
    const usize control = static_cast<usize>((unit[2] << 8) | unit[3]);
    ASSERT_LT(control + 6, unit.size());
    EXPECT_EQ(unit[control + 4], 0x00);  // Forced start.
    EXPECT_EQ(unit[control + 5], 0x03);  // The colours.
    EXPECT_EQ(unit[control + 6], 0x32);
    EXPECT_EQ(unit[control + 7], 0x10);

    const auto packs = subpicture_packs(unit, 90000, 80000, 25200);
    ASSERT_FALSE(packs.empty());
    for (const auto& p : packs) {
        EXPECT_EQ(p[3], 0xba);
        EXPECT_EQ(p[17], 0xbd);
    }
    EXPECT_EQ(packs[0][21], 0x80);  // The first pack has a PTS.
    EXPECT_EQ(packs[0][28], 0x20);  // Sub-stream 0x20.

    std::vector<u8> big(5000, 0x55);
    const auto many = subpicture_packs(big, 0, 0, 25200);
    EXPECT_EQ(many.size(), 3U);
}

/// Lays out a PGC: the header, the commands, the program map, the cells and the cell positions.
TEST(DvdIfo, WritesAPgc) {
    IfoPgc pgc;
    pgc.pre = {vm::set_gprm(0, 2)};
    pgc.post = {vm::call_ss_vtsm(vm::MenuId::root)};
    pgc.programs = {1, 2};
    IfoCell a;
    a.frames = 30 * 61 + 5;  // 61 s and 5 frames.
    a.first_sector = 0;
    a.last_vobu_sector = 100;
    a.last_sector = 120;
    a.stc_discontinuity = true;
    IfoCell b = a;
    b.cell_id = 2;
    b.stc_discontinuity = false;
    pgc.cells = {a, b};
    const auto bytes = write_pgc(pgc, true);
    EXPECT_EQ(bytes[2], 2);
    EXPECT_EQ(bytes[3], 2);
    EXPECT_EQ(bytes[4], 0x00);  // 2 × 61 s 5 frames = 2:02 and 10 frames.
    EXPECT_EQ(bytes[5], 0x02);
    EXPECT_EQ(bytes[6], 0x02);
    EXPECT_EQ(bytes[7], 0xc0 | 0x10);
    const usize commands = static_cast<usize>((bytes[0xe4] << 8) | bytes[0xe5]);
    EXPECT_EQ(commands, 0xecU);
    EXPECT_EQ(bytes[commands + 1], 1);  // One pre command.
    EXPECT_EQ(bytes[commands + 3], 1);  // One post command.
    const usize map = static_cast<usize>((bytes[0xe6] << 8) | bytes[0xe7]);
    EXPECT_EQ(map, commands + 8 + 16);
    EXPECT_EQ(bytes[map], 1);
    EXPECT_EQ(bytes[map + 1], 2);
    const usize cells = static_cast<usize>((bytes[0xe8] << 8) | bytes[0xe9]);
    EXPECT_EQ(bytes[cells], 0x02);  // STC discontinuity.
    EXPECT_EQ(bytes[cells + 0x13], 100);
    const usize positions = static_cast<usize>((bytes[0xea] << 8) | bytes[0xeb]);
    EXPECT_EQ(positions, cells + 48);
    EXPECT_EQ(bytes[positions + 7], 2);
}

/// Converts colours to Y, Cr, Cb in studio range.
TEST(DvdIfo, ConvertsPaletteColours) {
    EXPECT_EQ(palette_entry(0, 0, 0), 0x108080U);
    EXPECT_EQ(palette_entry(255, 255, 255), 0xeb8080U);
    const u32 red = palette_entry(255, 0, 0);
    EXPECT_EQ(red >> 16, 81U);
    EXPECT_EQ((red >> 8) & 0xff, 240U);
}

}  // namespace
}  // namespace dc::dvd
