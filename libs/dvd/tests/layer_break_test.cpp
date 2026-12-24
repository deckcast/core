// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/layer_break.hpp>

#include <gtest/gtest.h>

namespace dc::dvd {
namespace {

/// Makes a VTS IFO with one title of two cells: VOBUs at 0, 100, 200 (cell 2) and 300.
std::vector<u8> sample_ifo() {
    TitleSetIfo vts;
    IfoPgc pgc;
    pgc.programs = {1, 2};
    pgc.cells.resize(2);
    vts.title_pgcs.push_back(pgc);
    vts.chapters.push_back({{1, 1}, {1, 2}});
    vts.title_cells = {{1, 1, 0, 199}, {1, 2, 200, 399}};
    vts.title_vobus = {0, 100, 200, 300};
    vts.time_maps.push_back({});
    vts.menu_vob_sectors = 0;
    vts.title_vob_sectors = 400;
    return write_title_set_ifo(vts);
}

/// Reads the VOBUs and marks the cell starts.
TEST(DvdLayerBreak, ReadsTheBreakPoints) {
    const auto ifo = sample_ifo();
    auto points = title_break_points(ifo);
    ASSERT_TRUE(points.ok()) << points.error().message;
    const std::vector<BreakPoint> want{{0, true}, {100, false}, {200, true}, {300, false}};
    EXPECT_EQ(points.value(), want);
    auto vobs = title_vobs_sector(ifo);
    ASSERT_TRUE(vobs.ok());
    EXPECT_EQ(vobs.value() * 2048, ifo.size());  // No menu VOB: the titles follow the IFO.

    std::vector<u8> bad(ifo);
    bad[0] = 'X';
    EXPECT_FALSE(title_break_points(bad).ok());
    std::vector<u8> cut(ifo.begin(), ifo.begin() + 2048);
    EXPECT_FALSE(title_break_points(cut).ok());
}

/// Adds the start of the title VOBS on the disc to the points of each title set.
TEST(DvdLayerBreak, GivesTheDiscSectorsOfAllTitleSets) {
    const auto ifo = sample_ifo();
    const u64 vobs = ifo.size() / 2048;
    const std::vector<TitleSetFile> sets{{1000, ifo}, {5000, ifo}};
    auto points = disc_break_points(sets);
    ASSERT_TRUE(points.ok()) << points.error().message;
    ASSERT_EQ(points.value().size(), 8U);
    EXPECT_EQ(points.value()[1], (BreakPoint{1000 + vobs + 100, false}));
    EXPECT_EQ(points.value()[6], (BreakPoint{5000 + vobs + 200, true}));
    EXPECT_FALSE(disc_break_points(std::vector<TitleSetFile>{{0, std::vector<u8>(2048)}}).ok());
}

/// Puts the break on an ECC block with padding, prefers a cell start, and keeps layer 0 the larger layer.
TEST(DvdLayerBreak, ChoosesTheBreak) {
    // 1000 sectors: a VOBU at 505 (padding 7 gives 512) and a cell at 700 (padding 4 gives 704).
    const std::vector<BreakPoint> points{{300, true}, {505, false}, {700, true}, {990, false}};
    auto any = choose_layer_break(points, 1000, 900);
    ASSERT_TRUE(any.ok()) << any.error().message;
    EXPECT_EQ(any.value().layer0_sectors, 704U);
    EXPECT_EQ(any.value().padding, 4U);
    EXPECT_TRUE(any.value().cell_start);
    EXPECT_EQ(any.value().layer0_sectors % kEccSectors, 0U);

    // Layer 0 can hold only 600 sectors: the VOBU near the middle wins.
    auto small = choose_layer_break(points, 1000, 600);
    ASSERT_TRUE(small.ok());
    EXPECT_EQ(small.value().layer0_sectors, 512U);
    EXPECT_FALSE(small.value().cell_start);

    // Layer 1 cannot hold the rest.
    EXPECT_EQ(choose_layer_break(points, 1000, 400).error().code, ErrorCode::unsupported);
    EXPECT_FALSE(choose_layer_break({}, 1000, 900).ok());
}

}  // namespace
}  // namespace dc::dvd
