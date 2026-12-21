// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/ifo.hpp>

#include <gtest/gtest.h>

namespace dc::dvd {
namespace {

/// Makes a PGC with commands, two programs, two cells and a palette.
IfoPgc sample_pgc(u32 category, u16 first_vob) {
    IfoPgc pgc;
    pgc.category = category;
    pgc.pre = {vm::set_gprm(2, 7)};
    pgc.post = {vm::link_pgcn(1), vm::exit()};
    pgc.cell_commands = {vm::jump_tt(2)};
    pgc.programs = {1, 2};
    for (u8 c = 1; c <= 2; ++c) {
        IfoCell cell;
        cell.frames = 30 * c + 7;
        cell.first_sector = 100U * c;
        cell.last_vobu_sector = 100U * c + 40;
        cell.last_sector = 100U * c + 56;
        cell.vob_id = first_vob;
        cell.cell_id = c;
        cell.still = c == 2 ? 255 : 0;
        cell.stc_discontinuity = c == 1;
        pgc.cells.push_back(cell);
    }
    pgc.palette[1] = 0x00ff8080U;
    pgc.subpicture = true;
    pgc.next = 2;
    pgc.previous = 1;
    pgc.go_up = 3;
    pgc.still = 10;
    return pgc;
}

/// Writes a title set with menus, two titles, chapters, cells, VOBU maps and time maps, and reads the same back.
TEST(DvdIfoRead, ReadsTitleSetsBack) {
    TitleSetIfo vts;
    vts.video = {false, true};
    vts.menu_pgcs = {sample_pgc(0x83000000U, 1), sample_pgc(0x87000000U, 1)};
    vts.title_pgcs = {sample_pgc(0x81000000U, 1), sample_pgc(0x82000000U, 2)};
    vts.chapters = {{{1, 1}, {1, 2}}, {{2, 1}}};
    vts.menu_cells = {{1, 1, 0, 40}, {1, 2, 41, 99}};
    vts.title_cells = {{1, 1, 0, 1000}, {2, 1, 1001, 1500}};
    vts.menu_vobus = {0, 17};
    vts.title_vobus = {0, 17, 34};
    vts.time_unit = 2;
    vts.time_maps = {{0, 17}, {34}};
    vts.menu_vob_sectors = 100;
    vts.title_vob_sectors = 1501;
    const auto bytes = write_title_set_ifo(vts);

    auto read = read_title_set_ifo(bytes);
    ASSERT_TRUE(read.ok()) << read.error().message;
    const auto& r = read.value();
    EXPECT_EQ(r.video, vts.video);
    EXPECT_EQ(r.menu_pgcs, vts.menu_pgcs);
    EXPECT_EQ(r.title_pgcs, vts.title_pgcs);
    EXPECT_EQ(r.chapters, vts.chapters);
    EXPECT_EQ(r.menu_cells, vts.menu_cells);
    EXPECT_EQ(r.title_cells, vts.title_cells);
    EXPECT_EQ(r.menu_vobus, vts.menu_vobus);
    EXPECT_EQ(r.title_vobus, vts.title_vobus);
    EXPECT_EQ(r.time_unit, 2);
    EXPECT_EQ(r.time_maps, vts.time_maps);
    EXPECT_EQ(r.menu_vob_sectors, 100U);
    EXPECT_EQ(r.title_vob_sectors, 1501U);
    EXPECT_TRUE(r.menu_audio);
    EXPECT_TRUE(r.menu_subpicture);
}

/// Writes a video manager with a first-play PGC and three titles in two title sets, and reads the same back.
TEST(DvdIfoRead, ReadsVideoManagersBack) {
    TitleSetIfo vts;
    vts.title_pgcs = {sample_pgc(0x81000000U, 1)};
    vts.chapters = {{{1, 1}}};
    const auto set = write_title_set_ifo(vts);
    VideoManagerIfo vmg;
    vmg.video = {true, true};
    vmg.first_play.pre = {vm::set_gprm(0, 0), vm::jump_ss_vtsm(1, 1, vm::MenuId::root)};
    vmg.titles = {{3, 1, 1, 50, true}, {1, 1, 2, 50, false}, {2, 2, 1, 900, true}};
    vmg.provider = "TEST PROVIDER";
    auto read = read_video_manager_ifo(write_video_manager_ifo(vmg, {set, set}));
    ASSERT_TRUE(read.ok()) << read.error().message;
    const auto& r = read.value();
    EXPECT_EQ(r.title_sets, 2U);
    EXPECT_EQ(r.vmg.provider, "TEST PROVIDER");
    EXPECT_EQ(r.vmg.video, vmg.video);
    EXPECT_EQ(r.vmg.first_play.pre, vmg.first_play.pre);
    ASSERT_EQ(r.vmg.titles.size(), 3U);
    EXPECT_EQ(r.vmg.titles[0].chapters, 3U);
    EXPECT_TRUE(r.vmg.titles[0].commands);
    EXPECT_FALSE(r.vmg.titles[1].commands);
    EXPECT_EQ(r.vmg.titles[1].title_set_title, 2U);
    EXPECT_EQ(r.vmg.titles[2].title_set, 2U);
    EXPECT_EQ(r.vmg.titles[2].title_set_sector, 900U);
    EXPECT_TRUE(r.menu_pgcs.empty());
    EXPECT_TRUE(r.menu_cells.empty());
}

/// Refuses files that are not IFO files, and tables outside the file.
TEST(DvdIfoRead, RefusesBadFiles) {
    EXPECT_FALSE(read_video_manager_ifo({}).ok());
    EXPECT_FALSE(read_title_set_ifo(std::vector<u8>(4096, 0)).ok());
    TitleSetIfo vts;
    vts.title_pgcs = {sample_pgc(0x81000000U, 1)};
    vts.chapters = {{{1, 1}}};
    auto bytes = write_title_set_ifo(vts);
    EXPECT_FALSE(read_video_manager_ifo(bytes).ok());  // A title set is not a video manager.
    bytes.resize(2048);                                // The tables are cut off.
    EXPECT_FALSE(read_title_set_ifo(bytes).ok());
    EXPECT_FALSE(read_pgc(std::vector<u8>(100, 0), 0).ok());
}

}  // namespace
}  // namespace dc::dvd
