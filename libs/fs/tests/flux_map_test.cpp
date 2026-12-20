// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/flux_map.hpp>

#include <deckcast/fs/greaseweazle.hpp>
#include <deckcast/fs/scp.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

namespace dc::fs {
namespace {

/// Gives a track of one rotation at 300 rpm with an index pulse at the start: 0.2 s of 2 µs intervals at 1 MHz.
FluxTrack rotation_track() {
    FluxTrack t;
    t.sample_freq = 1000000;
    t.flux.assign(50000, 4);  // 4 µs intervals: bin 40.
    t.index = {0, 200000};
    return t;
}

/// Gives an ISO/IBM sector of 512 bytes at a cell of the track.
HfeSector sector_at(u32 number, usize cell, bool header_ok, bool data_ok) {
    HfeSector s;
    s.cylinder = 3;
    s.sector = number;
    s.size = 512;
    s.header_ok = header_ok;
    s.data_ok = data_ok;
    s.cell = cell;
    return s;
}

/// Gives the spot of a sector number, or nullptr.
const FluxSectorSpot* find_spot(const FluxSideMap& map, u32 number, FluxSectorState state) {
    const auto it = std::find_if(map.sectors.begin(), map.sectors.end(), [&](const FluxSectorSpot& s) {
        return s.sector == number && s.state == state;
    });
    return it == map.sectors.end() ? nullptr : &*it;
}

/// Gives the speed, the revolutions and the histogram of a track.
TEST(FluxMap, MeasuresTheTrack) {
    const auto track = rotation_track();
    EXPECT_FLOAT_EQ(flux_rpm(track), 300.0f);
    EXPECT_DOUBLE_EQ(rotation_cells(track, 2.0), 100000.0);
    FluxHistogram bins{};
    add_flux_histogram(track, bins);
    EXPECT_EQ(bins[40], 50000U);
    FluxTrack no_index = track;
    no_index.index.clear();
    EXPECT_EQ(flux_rpm(no_index), 0.0f);
    EXPECT_DOUBLE_EQ(rotation_cells(no_index, 1.0), 200000.0);
    FluxTrack long_interval;
    long_interval.sample_freq = 1000000;
    long_interval.flux = {100000};
    add_flux_histogram(long_interval, bins);
    EXPECT_EQ(bins.back(), 1U);
}

/// Collects reads of each sector over the revolutions, keeps bad IDs, and estimates the angle of a missing sector.
TEST(FluxMap, MapsTheSectorsOfASide) {
    const auto track = rotation_track();  // 100000 cells of 2 µs in one rotation.
    std::vector<HfeSector> sectors{
        sector_at(1, 1000, true, true),            // Sector 1 at 0.01.
        sector_at(2, 12000, true, false),          // Sector 2 at 0.12: bad data in the first revolution.
        sector_at(4, 45000, false, false),         // A bad ID at 0.45, not on a named sector.
        sector_at(1, 101000, true, true),          // Sector 1 again in the second revolution.
        sector_at(2, 112000, true, true),          // Sector 2 good in the second revolution.
        sector_at(5, 56000, true, false),          // Sector 5 with bad data only.
        sector_at(6, 167000, false, false),        // A bad ID at 0.67 in the second revolution...
        sector_at(6, 67100, true, true),           // ...on sector 6 found later with a good ID.
        sector_at(40, 80000, true, true),          // A good ID out of the range: not a sector of the disk.
    };
    const auto map = map_mfm_side(track, {3, 1, 2.0, 1, 6}, sectors);
    EXPECT_EQ(map.cylinder, 3U);
    EXPECT_EQ(map.head, 1U);
    EXPECT_EQ(map.revolutions, 1U);
    EXPECT_FALSE(map.unformatted);
    EXPECT_EQ(map.histogram[40], 50000U);

    const auto* one = find_spot(map, 1, FluxSectorState::good);
    ASSERT_NE(one, nullptr);
    EXPECT_NEAR(one->angle, 0.01f, 1e-5f);
    EXPECT_EQ(one->reads, 2U);
    EXPECT_EQ(one->good_reads, 2U);
    EXPECT_TRUE(one->placed);
    EXPECT_NEAR(one->span, (512.0f + 62.0f) * 16.0f / 100000.0f, 1e-6f);

    const auto* two = find_spot(map, 2, FluxSectorState::good);
    ASSERT_NE(two, nullptr);
    EXPECT_EQ(two->reads, 2U);
    EXPECT_EQ(two->good_reads, 1U);

    ASSERT_NE(find_spot(map, 5, FluxSectorState::bad_data), nullptr);
    ASSERT_NE(find_spot(map, 4, FluxSectorState::bad_header), nullptr);

    const auto* six = find_spot(map, 6, FluxSectorState::good);
    ASSERT_NE(six, nullptr);
    EXPECT_EQ(six->reads, 2U);  // The bad ID read joins sector 6.

    // Sector 3 was not found: its angle comes from sector 2 (the nearest number), one pitch later.
    const auto* three = find_spot(map, 3, FluxSectorState::missing);
    ASSERT_NE(three, nullptr);
    EXPECT_FALSE(three->placed);
    EXPECT_NEAR(three->angle, 0.12f + 1.0f / 6.0f, 1e-5f);

    EXPECT_TRUE(std::is_sorted(map.sectors.begin(), map.sectors.end(),
                               [](const FluxSectorSpot& a, const FluxSectorSpot& b) { return a.angle < b.angle; }));
    EXPECT_TRUE(std::none_of(map.sectors.begin(), map.sectors.end(),
                             [](const FluxSectorSpot& s) { return s.sector == 40; }));
}

/// Marks a side without sector IDs as unformatted, without missing sectors.
TEST(FluxMap, MarksAnEmptySide) {
    const auto map = map_mfm_side(rotation_track(), {7, 0, 2.0, 1, 9}, std::vector<HfeSector>{});
    EXPECT_TRUE(map.unformatted);
    EXPECT_TRUE(map.sectors.empty());
}

/// Gives the map of each side of an SCP image: every sector good, read once in each revolution, in angle order.
TEST(FluxMap, MapsAnScpImage) {
    FloppyTrackGeometry g;
    g.cylinders = 3;
    g.heads = 2;
    g.sectors = 9;
    g.cell_us = 2.0;
    g.track_cells = 100000;
    g.gap3 = 80;
    std::vector<u8> image(usize{g.cylinders} * g.heads * g.sectors * g.sector_bytes, 0xE5);
    const auto scp = decode_scp(save_scp_image(g, image).value()).value();
    const auto report = read_scp_image(scp);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& map = report.value().flux;
    EXPECT_FALSE(map.amiga);
    EXPECT_FLOAT_EQ(map.cell_us, 2.0f);
    EXPECT_EQ(map.first_sector, 1U);
    EXPECT_EQ(map.sectors_per_side, 9U);
    ASSERT_EQ(map.sides.size(), 6U);
    EXPECT_EQ(map.count(FluxSectorState::good), 54U);
    EXPECT_EQ(map.count(FluxSectorState::missing), 0U);
    for (usize i = 0; i < map.sides.size(); ++i) {
        const auto& side = map.sides[i];
        EXPECT_EQ(side.cylinder, i / 2);
        EXPECT_EQ(side.head, i % 2);
        EXPECT_NEAR(side.rpm, 300.0f, 1.0f);
        ASSERT_EQ(side.sectors.size(), 9U);
        for (u32 n = 0; n < 9; ++n) {
            EXPECT_EQ(side.sectors[n].sector, n + 1);  // No interleave: the numbers go round in order.
            EXPECT_GE(side.sectors[n].reads, 1U);
        }
        // The peaks of an MFM track at 2 µs cells are at 4, 6 and 8 µs.
        const auto peak = std::max_element(side.histogram.begin(), side.histogram.end()) - side.histogram.begin();
        EXPECT_TRUE(peak == 40 || peak == 60 || peak == 80) << peak;
    }
}

/// Gives the map of an Amiga disk from an SCP image.
TEST(FluxMap, MapsAnAmigaImage) {
    auto g = amiga_track_geometry(false);
    g.cylinders = 2;
    std::vector<u8> image(usize{g.cylinders} * g.heads * g.sectors * 512, 0x11);
    const auto scp = decode_scp(save_scp_image(g, image).value()).value();
    const auto report = read_scp_image(scp);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& map = report.value().flux;
    EXPECT_TRUE(map.amiga);
    EXPECT_EQ(map.first_sector, 0U);
    EXPECT_EQ(map.sectors_per_side, 11U);
    ASSERT_EQ(map.sides.size(), 4U);
    EXPECT_EQ(map.count(FluxSectorState::good), 44U);
    EXPECT_EQ(std::string(to_string(FluxSectorState::bad_data)), "bad data CRC");
}

}  // namespace
}  // namespace dc::fs
