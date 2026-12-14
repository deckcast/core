// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/image_burn.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "emulated_burner.hpp"

using dc::s32;
using dc::u8;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::Result;
using dc::cd::ImageBurnOptions;
using dc::cd::RawDiscLayout;
using dc::cd::RawSession;
using dc::cd::RawTrack;
using dc::cd::SectorForm;
using dc::cd::test::BurnerState;
using dc::cd::test::make_drive;

/// Gives a two-session layout: an audio track and a Mode 1 track with a pregap and an index 2 in session 1,
/// and a CD-ROM XA track in session 2 at the address that the emulated drive gives.
RawDiscLayout two_sessions() {
    RawTrack audio;
    audio.start = 0;
    audio.end = 600;
    audio.isrc = "USABC2600001";
    RawTrack data;
    data.form = SectorForm::mode1;
    data.control = 0x04;
    data.pregap = 600;
    data.start = 750;
    data.end = 1500;
    data.indexes = {1000};
    RawTrack xa;
    xa.form = SectorForm::mode2_xa;
    xa.control = 0x04;
    xa.pregap = 12900;
    xa.start = 12900;
    xa.end = 13500;
    RawSession first;
    first.tracks = {audio, data};
    RawSession second;
    second.disc_type = 0x20;
    second.tracks = {xa};
    RawDiscLayout layout;
    layout.sessions = {first, second};
    layout.mcn = "0123456789012";
    return layout;
}

/// Gives the byte of the test source at a position of a sector.
u8 sector_byte(s32 lba, usize at) {
    return static_cast<u8>((static_cast<usize>(lba) * 13U + at * 7U + 1U) & 0xFFU);
}

/// Gives a source that fills each sector with sector_byte() and keeps the sectors that it was asked for.
dc::cd::RawSectorSource counting_source(std::vector<s32>& asked) {
    return [&asked](s32 first, std::span<u8> out) -> Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            const auto lba = first + static_cast<s32>(i / 2352);
            if (i % 2352 == 0) {
                asked.push_back(lba);
            }
            out[i] = sector_byte(lba, i % 2352);
        }
        return {};
    };
}

/// Gives the options of a fast test: no waits.
ImageBurnOptions fast_options() {
    ImageBurnOptions options;
    options.burn.poll_interval = std::chrono::milliseconds(0);
    return options;
}

/// Gives the LBA of the absolute time of a cue sheet entry.
s32 entry_lba(const std::vector<u8>& cue, usize entry) {
    const usize at = entry * 8;
    return cue[at + 5] * 4500 + cue[at + 6] * 75 + cue[at + 7] - 150;
}

}  // namespace

/// The data forms and the session write start follow the cue sheet rules.
TEST(ImageBurn, DataFormsAndWriteStart) {
    EXPECT_EQ(dc::cd::data_form_of(SectorForm::audio), 0x00);
    EXPECT_EQ(dc::cd::data_form_of(SectorForm::mode1), 0x11);
    EXPECT_EQ(dc::cd::data_form_of(SectorForm::mode2_xa), 0x21);
    EXPECT_EQ(dc::cd::data_form_of(SectorForm::mode2_formless), 0x31);
    const auto layout = two_sessions();
    EXPECT_EQ(dc::cd::session_write_start(layout.sessions[0]), -150);
    EXPECT_EQ(dc::cd::session_write_start(layout.sessions[1]), 12750);
    RawSession long_pregap = layout.sessions[1];
    long_pregap.tracks[0].pregap = 12600;
    EXPECT_EQ(dc::cd::session_write_start(long_pregap), 12600);
}

/// The cue sheet of each session has the lead-in, the catalogue number, the ISRC, the indexes and the lead-out.
TEST(ImageBurn, CueSheets) {
    const auto layout = two_sessions();
    const auto first = dc::cd::make_session_cue_sheet(layout.sessions[0], 1, layout.mcn);
    // Lead-in, 2 MCN, 2 ISRC, track 1 index 0 and 1, track 2 index 0, 1 and 2, lead-out.
    ASSERT_EQ(first.size(), 11U * 8U);
    EXPECT_EQ(first[0], 0x01);
    EXPECT_EQ(first[3], 0x01);  // The drive makes the lead-in of an audio first track.
    EXPECT_EQ(first[8], 0x02);
    EXPECT_EQ(std::string(first.begin() + 9, first.begin() + 16), "0123456");
    EXPECT_EQ(first[24], 0x03);
    EXPECT_EQ(first[25], 1);
    const std::vector<std::vector<int>> entries = {{0x01, 1, 0, 0x00, -150}, {0x01, 1, 1, 0x00, 0},
                                                   {0x41, 2, 0, 0x11, 600},  {0x41, 2, 1, 0x11, 750},
                                                   {0x41, 2, 2, 0x11, 1000}, {0x41, 0xAA, 1, 0x14, 1500}};
    for (usize e = 0; e < entries.size(); ++e) {
        const usize at = (5 + e) * 8;
        EXPECT_EQ(first[at], entries[e][0]) << e;
        EXPECT_EQ(first[at + 1], entries[e][1]) << e;
        EXPECT_EQ(first[at + 2], entries[e][2]) << e;
        EXPECT_EQ(first[at + 3], entries[e][3]) << e;
        EXPECT_EQ(entry_lba(first, 5 + e), entries[e][4]) << e;
    }

    const auto second = dc::cd::make_session_cue_sheet(layout.sessions[1], 3, layout.mcn);
    ASSERT_EQ(second.size(), 4U * 8U);  // No catalogue number after the first session.
    EXPECT_EQ(second[0], 0x41);
    EXPECT_EQ(second[3], 0x24);
    EXPECT_EQ(second[9], 3);
    EXPECT_EQ(second[11], 0x21);
    EXPECT_EQ(entry_lba(second, 1), 12750);
    EXPECT_EQ(entry_lba(second, 2), 12900);
    EXPECT_EQ(second[25], 0xAA);
    EXPECT_EQ(entry_lba(second, 3), 13500);
}

/// A two-session image goes to the disc with one cue sheet and one Write Parameters page for each session.
TEST(ImageBurn, WritesTwoSessions) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    std::vector<s32> asked;
    double last = 0;
    auto written =
        dc::cd::write_image_disc(drive, two_sessions(), counting_source(asked), fast_options(), [&](double f) {
            last = f;
            return true;
        });
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(last, 1.0);
    ASSERT_EQ(state->cue_sheets.size(), 2U);
    ASSERT_EQ(state->mode_pages.size(), 2U);
    EXPECT_EQ(state->mode_pages[0][2] & 0x0F, 0x02);
    EXPECT_EQ(state->mode_pages[0][3], 0xC0);
    EXPECT_EQ(state->mode_pages[0][4] & 0x0F, 0x00);
    EXPECT_EQ(state->mode_pages[0][8], 0x00);
    EXPECT_EQ(state->mode_pages[1][3], 0x00);
    EXPECT_EQ(state->mode_pages[1][8], 0x20);
    EXPECT_FALSE(state->appendable);

    // The source gives each held sector once, in order; the pregaps that the image does not hold are zeros.
    ASSERT_EQ(asked.size(), 1500U + 600U);
    EXPECT_EQ(asked.front(), 0);
    EXPECT_EQ(asked[1500], 12900);
    for (s32 lba : {-150, -1, 12750, 12899}) {
        const auto& sector = state->sectors.at(lba);
        ASSERT_EQ(sector.size(), 2352U);
        EXPECT_EQ(std::count(sector.begin(), sector.end(), u8{0}), 2352) << lba;
    }
    for (s32 lba : {0, 599, 600, 1499, 12900, 13499}) {
        const auto& sector = state->sectors.at(lba);
        ASSERT_EQ(sector.size(), 2352U);
        EXPECT_EQ(sector[0], sector_byte(lba, 0)) << lba;
        EXPECT_EQ(sector[2351], sector_byte(lba, 2351)) << lba;
    }
    EXPECT_EQ(state->sectors.count(1500), 0U);
    EXPECT_EQ(state->sectors.count(13500), 0U);
}

/// With keep_open, the last session also leaves the disc appendable.
TEST(ImageBurn, KeepOpen) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    std::vector<s32> asked;
    auto layout = two_sessions();
    layout.sessions.pop_back();
    auto options = fast_options();
    options.keep_open = true;
    options.burn.test_write = true;
    ASSERT_TRUE(dc::cd::write_image_disc(drive, layout, counting_source(asked), options).ok());
    ASSERT_EQ(state->mode_pages.size(), 1U);
    EXPECT_EQ(state->mode_pages[0][3], 0xC0);
    EXPECT_EQ(state->mode_pages[0][2] & 0x10, 0x10);
    EXPECT_TRUE(state->appendable);
}

/// A drive that puts the next session at another address stops the write: the data of the image would not fit.
TEST(ImageBurn, RefusesAnotherSessionAddress) {
    auto state = std::make_shared<BurnerState>();
    state->session_gap_extra = 75;
    auto drive = make_drive(state);
    std::vector<s32> asked;
    auto written = dc::cd::write_image_disc(drive, two_sessions(), counting_source(asked), fast_options());
    ASSERT_FALSE(written.ok());
    EXPECT_EQ(written.error().code, ErrorCode::conflict);
    EXPECT_NE(written.error().message.find("LBA 12975"), std::string::npos) << written.error().message;
    EXPECT_EQ(state->cue_sheets.size(), 1U);
}

/// A disc that is not blank, a disc that is too small, a cancel and bad layouts fail before or during the write.
TEST(ImageBurn, Refusals) {
    std::vector<s32> asked;
    {
        auto state = std::make_shared<BurnerState>();
        state->blank = false;
        auto drive = make_drive(state);
        auto written = dc::cd::write_image_disc(drive, two_sessions(), counting_source(asked), fast_options());
        ASSERT_FALSE(written.ok());
        EXPECT_EQ(written.error().code, ErrorCode::conflict);
    }
    {
        auto state = std::make_shared<BurnerState>();
        state->last_lead_out = 1000;
        auto drive = make_drive(state);
        auto written = dc::cd::write_image_disc(drive, two_sessions(), counting_source(asked), fast_options());
        ASSERT_FALSE(written.ok());
        EXPECT_EQ(written.error().code, ErrorCode::invalid_argument);
    }
    {
        auto state = std::make_shared<BurnerState>();
        auto drive = make_drive(state);
        auto written = dc::cd::write_image_disc(drive, two_sessions(), counting_source(asked), fast_options(),
                                                [](double f) { return f < 0.5; });
        ASSERT_FALSE(written.ok());
        EXPECT_EQ(written.error().code, ErrorCode::conflict);
        EXPECT_TRUE(state->synced);  // The drive is told to stop.
    }
    const auto refused = [](const RawDiscLayout& layout) {
        auto result = dc::cd::validate_raw_layout(layout);
        return !result.ok() && result.error().code == ErrorCode::invalid_argument;
    };
    EXPECT_TRUE(refused(RawDiscLayout{}));
    auto layout = two_sessions();
    layout.sessions[0].tracks[1].pregap = 650;  // A space between two tracks.
    EXPECT_TRUE(refused(layout));
    layout = two_sessions();
    layout.sessions[0].tracks[1].indexes = {700};  // An index before index 1.
    EXPECT_TRUE(refused(layout));
    layout = two_sessions();
    layout.sessions[1].tracks[0].pregap = layout.sessions[1].tracks[0].start = 1500;
    EXPECT_TRUE(refused(layout));
    layout = two_sessions();
    layout.sessions[0].tracks[0].isrc = "us-abc";
    EXPECT_TRUE(refused(layout));
    layout = two_sessions();
    layout.mcn = "12345";
    EXPECT_TRUE(refused(layout));
    layout = two_sessions();
    layout.sessions[1].tracks.clear();
    EXPECT_TRUE(refused(layout));
    EXPECT_TRUE(dc::cd::validate_raw_layout(two_sessions()).ok());
}
