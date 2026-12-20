// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/greaseweazle.hpp>

#include <gtest/gtest.h>

#include <algorithm>

#include <atomic>
#include <memory>
#include <vector>

#include "greaseweazle_emulator.hpp"

namespace dc::fs {
namespace {

/// Makes an image of a format with a pattern that differs in each sector.
std::vector<u8> pattern_image(const FloppyFormat& f, u32 seed) {
    std::vector<u8> image(static_cast<usize>(f.bytes()));
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>((i / 512) * 13 + i * seed + (i >> 9));
    }
    return image;
}

/// Opens a board on the emulated port.
Greaseweazle open_board(test::GwEmulatorState& state) {
    auto gw = Greaseweazle::open(std::make_unique<test::GwEmulatorPort>(state));
    EXPECT_TRUE(gw.ok()) << (gw.ok() ? "" : gw.error().message);
    return std::move(gw).value();
}

/// Clears the command state with 10000 then 9600 baud and reads the facts of the board.
TEST(Greaseweazle, OpensTheBoard) {
    test::GwEmulatorState state;
    auto gw = open_board(state);
    EXPECT_EQ(state.bauds, (std::vector<u32>{10000, 9600}));
    EXPECT_EQ(gw.info().major, 1u);
    EXPECT_EQ(gw.info().minor, 5u);
    EXPECT_TRUE(gw.info().main_firmware);
    EXPECT_EQ(gw.info().sample_freq, 72000000u);
    EXPECT_EQ(gw.info().hw_model, 7u);
    EXPECT_EQ(to_string(GwAck::write_protected), "Disk is write protected");
}

/// Gives the density, the speed and a gap 3 that fits for each floppy format.
TEST(Greaseweazle, GivesTheTrackGeometry) {
    for (const auto& f : floppy_formats()) {
        auto g = track_geometry(f);
        ASSERT_TRUE(g.ok()) << f.name << ": " << g.error().message;
        EXPECT_GE(g.value().gap3, 1u) << f.name;
        std::vector<std::vector<u8>> sectors(f.sectors_per_track, std::vector<u8>(512));
        MfmTrackLayout layout;
        layout.gap3 = g.value().gap3;
        layout.cells = g.value().track_cells;
        EXPECT_TRUE(encode_mfm_track(layout, sectors).ok()) << f.name;
    }
    const auto hd = track_geometry(*find_floppy_format("1.44 MB")).value();
    EXPECT_EQ(hd.cell_us, 1.0);
    EXPECT_EQ(hd.gap3, 84u);
    EXPECT_EQ(hd.track_cells, 200000u);
    EXPECT_EQ(track_geometry(*find_floppy_format("720 KB")).value().cell_us, 2.0);
    EXPECT_EQ(track_geometry(*find_floppy_format("1.2 MB")).value().rpm, 360u);
    EXPECT_EQ(track_geometry(*find_floppy_format("2.88 MB")).value().cell_us, 0.5);
    EXPECT_LT(track_geometry(*find_floppy_format("DMF 1.68 MB")).value().gap3, 20u);
}

/// Reads a 1.44 MB disk, also after a flux overflow, and turns the motor off at the end.
TEST(Greaseweazle, ReadsADisk) {
    const auto& format = *find_floppy_format("1.44 MB");
    const auto g = track_geometry(format).value();
    const auto image = pattern_image(format, 3);
    test::GwEmulatorState state;
    test::load_gw_disk(state, g, image);
    state.overflows = 1;
    auto gw = open_board(state);
    u32 calls = 0;
    auto report = read_floppy(gw, g, {},  /// Counts the track sides.
                              [&calls](u32, u32) { ++calls; });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().bad.empty());
    EXPECT_EQ(calls, 160u);
    EXPECT_EQ(report.value().image, image);
    EXPECT_FALSE(state.motor);
    EXPECT_FALSE(state.selected);
    // The read keeps a sector map of each side, as a flux image does.
    const FluxMap& map = report.value().flux;
    EXPECT_FALSE(map.amiga);
    EXPECT_EQ(map.sides.size(), 160U);
    EXPECT_EQ(map.sectors_per_side, 18U);
    EXPECT_EQ(map.count(FluxSectorState::good), 160U * 18U);
    EXPECT_EQ(map.sides[3].cylinder, 1U);
    EXPECT_EQ(map.sides[3].head, 1U);
    EXPECT_NEAR(map.sides[3].rpm, 300.0f, 3.0f);
    EXPECT_GT(map.sides[3].histogram[20], 0U);  // Peaks at 2, 3 and 4 cells of 1 µs.
}

/// Writes a 720 KB image to a blank disk with verify, and reads it back.
TEST(Greaseweazle, WritesAndVerifiesADisk) {
    const auto& format = *find_floppy_format("720 KB");
    const auto g = track_geometry(format).value();
    const auto image = pattern_image(format, 5);
    test::GwEmulatorState state;
    auto gw = open_board(state);
    auto written = write_floppy(gw, g, image);
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_TRUE(written.value().bad.empty());
    EXPECT_EQ(state.writes, 160);
    auto read = read_floppy(gw, g);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().image, image);
    EXPECT_FALSE(write_floppy(gw, g, std::vector<u8>(100)).ok());
}

/// Refuses to write a write-protected disk.
TEST(Greaseweazle, RefusesAWriteProtectedDisk) {
    const auto& format = *find_floppy_format("360 KB");
    const auto g = track_geometry(format).value();
    test::GwEmulatorState state;
    state.write_protected = true;
    auto gw = open_board(state);
    auto written = write_floppy(gw, g, pattern_image(format, 1));
    ASSERT_FALSE(written.ok());
    EXPECT_EQ(written.error().code, ErrorCode::io);
    EXPECT_NE(written.error().message.find("write protected"), std::string::npos);
    EXPECT_FALSE(state.motor);
}

/// Names a damaged sector, keeps zeros for it, and stops at it when asked.
TEST(Greaseweazle, ReportsBadSectors) {
    const auto& format = *find_floppy_format("720 KB");
    const auto g = track_geometry(format).value();
    const auto image = pattern_image(format, 7);
    test::GwEmulatorState state;
    test::load_gw_disk(state, g, image);
    // Change flux in the middle of the data of the third sector of cylinder 4, head 1.
    auto& flux = state.tracks[{4, 1}];
    for (usize i = flux.size() * 30 / 100; i < flux.size() * 30 / 100 + 40; ++i) {
        flux[i] = flux[i] == 144 ? 288 : 144;
    }
    auto gw = open_board(state);
    FloppyReadOptions options;
    options.retries = 1;
    auto report = read_floppy(gw, g, options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_FALSE(report.value().bad.empty());
    EXPECT_EQ(report.value().bad[0].cylinder, 4u);
    EXPECT_EQ(report.value().bad[0].head, 1u);
    EXPECT_EQ(report.value().retried_tracks, 1u);
    // The map shows the bad sector of that side.
    const FluxSideMap& side = report.value().flux.sides[4 * 2 + 1];
    EXPECT_EQ(std::count_if(side.sectors.begin(), side.sectors.end(),
                            [](const FluxSectorSpot& s) { return s.state != FluxSectorState::good; }),
              static_cast<std::ptrdiff_t>(report.value().bad.size()));
    options.stop_on_error = true;
    auto stopped = read_floppy(gw, g, options);
    ASSERT_FALSE(stopped.ok());
    EXPECT_NE(stopped.error().message.find("Cylinder 4, head 1"), std::string::npos);
}

/// Gives a test ADF image of n bytes.
std::vector<u8> pattern_adf(usize n) {
    std::vector<u8> image(n);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>((i / 512) * 7 + i * 3);
    }
    return image;
}

/// Gives the Amiga geometry: 80 cylinders, 2 heads and 11 or 22 sectors from sector 0, with the Amiga encoding.
TEST(Greaseweazle, GivesTheAmigaGeometry) {
    const auto dd = amiga_track_geometry(false);
    EXPECT_EQ(dd.encoding, TrackEncoding::amiga_mfm);
    EXPECT_EQ(dd.sectors, 11U);
    EXPECT_EQ(dd.first_sector, 0U);
    EXPECT_DOUBLE_EQ(dd.cell_us, 2.0);
    EXPECT_EQ(usize{dd.cylinders} * dd.heads * dd.sectors * dd.sector_bytes, 901120U);
    const auto hd = amiga_track_geometry(true);
    EXPECT_EQ(hd.sectors, 22U);
    EXPECT_DOUBLE_EQ(hd.cell_us, 1.0);
    EXPECT_FALSE(encode_track_side(dd, 0, 0, {std::vector<u8>(512)}).ok());
}

/// Reads a high density Amiga disk, writes a double density ADF image with verify, and reports missing sectors.
TEST(Greaseweazle, ReadsAndWritesAmigaDisks) {
    {
        const auto hd = amiga_track_geometry(true);
        const auto image = pattern_adf(1802240);
        test::GwEmulatorState state;
        test::load_gw_disk(state, hd, image);
        auto gw = open_board(state);
        auto read = read_floppy(gw, hd, {{}, 1, 0});
        ASSERT_TRUE(read.ok()) << read.error().message;
        EXPECT_TRUE(read.value().bad.empty());
        EXPECT_EQ(read.value().image, image);
        EXPECT_TRUE(read.value().flux.amiga);
        EXPECT_EQ(read.value().flux.count(FluxSectorState::good), 160U * 22U);
    }
    const auto g = amiga_track_geometry(false);
    const auto image = pattern_adf(901120);
    test::GwEmulatorState state;
    auto gw = open_board(state);
    auto written = write_floppy(gw, g, image);
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_TRUE(written.value().bad.empty());
    EXPECT_EQ(state.writes, 160);
    auto back = read_floppy(gw, g);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().image, image);

    // A track side of another cylinder gives "not found" for its sectors.
    state.tracks[{5, 1}] = state.tracks[{6, 1}];
    auto moved = read_floppy(gw, g, {{}, 1, 0});
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    ASSERT_EQ(moved.value().bad.size(), 11U);
    EXPECT_EQ(moved.value().bad.front().cylinder, 5U);
    EXPECT_EQ(moved.value().bad.front().head, 1U);
    EXPECT_EQ(moved.value().bad.front().problem, "not found");
}

/// Reads a 40-track disk in an 80-track drive with double steps, and stops at a cancel.
TEST(Greaseweazle, DoubleStepsAndCancels) {
    const auto& format = *find_floppy_format("360 KB");
    const auto g = track_geometry(format).value();
    const auto image = pattern_image(format, 9);
    test::GwEmulatorState state;
    test::load_gw_disk(state, g, image, 2);
    auto gw = open_board(state);
    FloppyReadOptions options;
    options.drive.double_step = true;
    auto report = read_floppy(gw, g, options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().image, image);
    EXPECT_EQ(state.max_cylinder, 78);
    std::atomic<bool> cancel{true};
    auto stopped = read_floppy(gw, g, options, {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::fs
