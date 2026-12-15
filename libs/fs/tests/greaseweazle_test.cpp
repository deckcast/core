// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/greaseweazle.hpp>

#include <gtest/gtest.h>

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
    options.stop_on_error = true;
    auto stopped = read_floppy(gw, g, options);
    ASSERT_FALSE(stopped.ok());
    EXPECT_NE(stopped.error().message.find("Cylinder 4, head 1"), std::string::npos);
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
