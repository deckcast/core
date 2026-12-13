// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/mmc.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "emulated_burner.hpp"

using dc::s32;
using dc::s64;
using dc::u16;
using dc::u8;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::Result;
using dc::cd::DataBurnOptions;
using dc::cd::DataBurnReport;
using dc::cd::DataWriteMode;
using dc::cd::write_data_disc;
using dc::cd::WriteModel;
using dc::cd::test::BurnerState;
using dc::cd::test::make_drive;
namespace profile = dc::cd::profile;

/// Gives byte i of the test data: a pattern that differs for each sector.
u8 data_byte(s64 i) {
    return static_cast<u8>((i / 2048) * 31 + (i % 2048) * 7);
}

/// Gives a source of the test data from the first byte.
dc::cd::DataSource data_source() {
    auto at = std::make_shared<s64>(0);
    return [at](std::span<u8> out) -> Result<void> {
        for (auto& b : out) {
            b = data_byte((*at)++);
        }
        return {};
    };
}

/// Gives options with no waits.
DataBurnOptions quick() {
    DataBurnOptions options;
    options.burn.poll_interval = std::chrono::milliseconds(0);
    return options;
}

/// Checks that the writer has sectors sectors of the test data from start, then zeros to the end.
void expect_data(const BurnerState& state, s32 start, s64 sectors, s32 padded) {
    ASSERT_EQ(state.sectors.size(), static_cast<usize>(padded));
    int good = 0;
    for (s32 i = 0; i < padded; ++i) {
        const auto& sector = state.sectors.at(start + i);
        ASSERT_EQ(sector.size(), 2048U) << i;
        bool same = true;
        for (usize b = 0; b < 2048; ++b) {
            const u8 expected = i < sectors ? data_byte(s64{i} * 2048 + static_cast<s64>(b)) : u8{0};
            same = same && sector[b] == expected;
        }
        good += same ? 1 : 0;
    }
    EXPECT_EQ(good, padded);
}

/// Writes a data CD track at once: the Write Parameters page (TAO, Mode 1, 2048-byte blocks), the
/// data at the next writable address, and the close of the session.
TEST(DataBurn, CdTrackAtOnce) {
    auto state = std::make_shared<BurnerState>();
    state->busy_writes = 3;
    auto drive = make_drive(state);
    auto report = write_data_disc(drive, 400, data_source(), quick());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(report.value().profile, profile::cd_r);
    EXPECT_EQ(report.value().model, WriteModel::cd_track_at_once);
    EXPECT_EQ(report.value().mode, DataWriteMode::track_at_once);
    EXPECT_EQ(report.value().start, 0);
    EXPECT_EQ(report.value().sectors, 400);
    EXPECT_FALSE(report.value().appendable);
    ASSERT_GE(state->mode_page.size(), 16U);
    EXPECT_EQ(state->mode_page[2] & 0x0F, 0x01);
    EXPECT_EQ(state->mode_page[2] & 0x40, 0x40);
    EXPECT_EQ(state->mode_page[3], 0x04);
    EXPECT_EQ(state->mode_page[4] & 0x0F, 0x08);
    EXPECT_EQ(state->info_tracks, std::vector<dc::u32>{0xFF});
    expect_data(*state, 0, 400, 400);
    EXPECT_EQ(state->closes, (std::vector<std::pair<int, int>>{{2, 0}}));
}

/// Pads a short CD track to 300 sectors, and keeps the CD appendable with Multi-session 11b.
TEST(DataBurn, CdPaddingAndMultisession) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto options = quick();
    options.keep_appendable = true;
    auto report = write_data_disc(drive, 10, data_source(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().sectors, 300);
    EXPECT_TRUE(report.value().appendable);
    EXPECT_EQ(state->mode_page[3], 0xC4);
    expect_data(*state, 0, 10, 300);
}

/// Writes two sessions on a CD-R and reads the start of the last session with READ TOC format 1. The second
/// session starts at the next writable address after the first one.
TEST(DataBurn, SessionInfo) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    EXPECT_FALSE(drive.read_session_info().ok());
    auto options = quick();
    options.keep_appendable = true;
    ASSERT_TRUE(write_data_disc(drive, 400, data_source(), options).ok());
    auto first = drive.read_session_info();
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().last_session, 1);
    EXPECT_EQ(first.value().start, 0);
    EXPECT_TRUE(first.value().data);

    state->appendable = true;
    auto second = write_data_disc(drive, 400, data_source(), options);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_GT(second.value().start, 400);
    auto last = drive.read_session_info();
    ASSERT_TRUE(last.ok());
    EXPECT_EQ(last.value().last_session, 2);
    EXPECT_EQ(last.value().first_track, 2);
    EXPECT_EQ(last.value().start, second.value().start);
}

/// Writes a DVD-R at once: RESERVE TRACK of whole 32 KiB blocks, DAO, track mode 5, and no close.
TEST(DataBurn, DvdMinusAtOnce) {
    auto state = std::make_shared<BurnerState>();
    state->profile = profile::dvd_r;
    state->last_lead_out = 2298496;
    auto drive = make_drive(state);
    auto report = write_data_disc(drive, 1000, data_source(), quick());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(report.value().mode, DataWriteMode::at_once);
    EXPECT_EQ(report.value().sectors, 1008);
    EXPECT_EQ(state->reserved, 1008U);
    EXPECT_EQ(state->mode_page[2] & 0x0F, 0x02);
    EXPECT_EQ(state->mode_page[3], 0x05);
    EXPECT_EQ(state->info_tracks, std::vector<dc::u32>{1});
    expect_data(*state, 0, 1000, 1008);
    EXPECT_TRUE(state->closes.empty());
}

/// Writes a DVD-RW incrementally when the disc stays appendable: fixed packets of 16 sectors, then
/// CLOSE TRACK of the open track and CLOSE SESSION.
TEST(DataBurn, DvdMinusIncremental) {
    auto state = std::make_shared<BurnerState>();
    state->profile = profile::dvd_rw_sequential;
    state->last_lead_out = 2298496;
    state->blank = false;
    state->appendable = true;
    state->last_track = 3;
    state->data_start = 50000;
    auto drive = make_drive(state);
    auto options = quick();
    options.keep_appendable = true;
    auto report = write_data_disc(drive, 64, data_source(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_EQ(report.value().mode, DataWriteMode::incremental);
    EXPECT_EQ(report.value().start, 50000);
    EXPECT_TRUE(report.value().appendable);
    EXPECT_EQ(state->mode_page[2] & 0x2F, 0x20);  // LS_V and write type 0.
    EXPECT_EQ(state->mode_page[3], 0xE5);         // Multi-session 11b, FP and track mode 5.
    EXPECT_EQ(state->mode_page[5], 16);
    EXPECT_EQ(state->mode_page[13], 16);
    EXPECT_EQ(state->reserved, 0U);
    expect_data(*state, 50000, 64, 64);
    EXPECT_EQ(state->closes, (std::vector<std::pair<int, int>>{{1, 3}, {2, 0}}));
}

/// Writes DVD+R and BD-R with no Write Parameters page, then closes the track and finalizes the disc
/// (101b for DVD+R, 110b for BD-R), or closes only the session.
TEST(DataBurn, PlusAndBdR) {
    const std::pair<u16, int> cases[] = {
        {profile::dvd_plus_r, 5}, {profile::dvd_plus_r_dl, 5}, {profile::bd_r_sequential, 6}};
    for (const auto& [kind, finalize] : cases) {
        for (bool appendable : {false, true}) {
            auto state = std::make_shared<BurnerState>();
            state->profile = kind;
            state->last_lead_out = 12219392;
            auto drive = make_drive(state);
            auto options = quick();
            options.keep_appendable = appendable;
            auto report = write_data_disc(drive, 33, data_source(), options);
            ASSERT_TRUE(report.ok()) << report.error().message;
            EXPECT_TRUE(state->error.empty()) << state->error;
            EXPECT_EQ(report.value().model, WriteModel::sequential_plus);
            EXPECT_TRUE(state->mode_pages.empty()) << kind;
            expect_data(*state, 0, 33, 48);
            const int last = appendable ? 2 : finalize;
            EXPECT_EQ(state->closes, (std::vector<std::pair<int, int>>{{1, 1}, {last, 0}})) << kind;
            EXPECT_EQ(report.value().appendable, appendable);
        }
    }
}

/// Starts the background format of a new DVD+RW (format type 26h), writes from LBA 0 and stops the
/// format. A formatted DVD+RW gets no format and no close.
TEST(DataBurn, DvdPlusRw) {
    auto state = std::make_shared<BurnerState>();
    state->profile = profile::dvd_plus_rw;
    state->last_lead_out = 2295104;
    state->background_format = 0;
    auto drive = make_drive(state);
    auto report = write_data_disc(drive, 20, data_source(), quick());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(state->error.empty()) << state->error;
    EXPECT_TRUE(report.value().formatted);
    EXPECT_EQ(report.value().model, WriteModel::overwrite);
    EXPECT_EQ(state->format_list, (std::vector<u8>{0, 0x02, 0, 8, 0xFF, 0xFF, 0xFF, 0xFF, 0x98, 0, 0, 0}));
    EXPECT_TRUE(state->mode_pages.empty());
    expect_data(*state, 0, 20, 32);
    EXPECT_EQ(state->closes, (std::vector<std::pair<int, int>>{{2, 0}}));

    auto formatted = std::make_shared<BurnerState>();
    formatted->profile = profile::dvd_plus_rw;
    formatted->last_lead_out = 2295104;
    formatted->blank = false;
    auto again = make_drive(formatted);
    report = write_data_disc(again, 20, data_source(), quick());
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_FALSE(report.value().formatted);
    EXPECT_TRUE(formatted->format_list.empty());
    EXPECT_TRUE(formatted->closes.empty());
    expect_data(*formatted, 0, 20, 32);
}

/// Refuses options that the media does not have, discs that cannot be written, and data that does
/// not fit. A cancel stops the write.
TEST(DataBurn, Refusals) {
    const auto refused = [](BurnerState setup, s64 sectors, DataBurnOptions options) {
        auto state = std::make_shared<BurnerState>(std::move(setup));
        auto drive = make_drive(state);
        options.burn.poll_interval = std::chrono::milliseconds(0);
        auto report = write_data_disc(drive, sectors, data_source(), options);
        return report.ok() ? std::optional<ErrorCode>{} : std::optional<ErrorCode>{report.error().code};
    };
    BurnerState cd;
    EXPECT_EQ(refused(cd, 0, {}), ErrorCode::invalid_argument);
    DataBurnOptions at_once;
    at_once.mode = DataWriteMode::at_once;
    EXPECT_EQ(refused(cd, 10, at_once), ErrorCode::invalid_argument);
    BurnerState closed;
    closed.blank = false;
    EXPECT_EQ(refused(closed, 10, {}), ErrorCode::conflict);
    BurnerState small;
    small.last_lead_out = 299;
    EXPECT_EQ(refused(small, 10, {}), ErrorCode::invalid_argument);

    BurnerState dvd_minus;
    dvd_minus.profile = profile::dvd_r;
    at_once.keep_appendable = true;
    EXPECT_EQ(refused(dvd_minus, 10, at_once), ErrorCode::invalid_argument);
    DataBurnOptions tao;
    tao.mode = DataWriteMode::track_at_once;
    EXPECT_EQ(refused(dvd_minus, 10, tao), ErrorCode::invalid_argument);

    BurnerState plus;
    plus.profile = profile::dvd_plus_r;
    DataBurnOptions test;
    test.burn.test_write = true;
    EXPECT_EQ(refused(plus, 10, test), ErrorCode::invalid_argument);

    BurnerState bd_re;
    bd_re.profile = profile::bd_re;
    EXPECT_EQ(refused(bd_re, 10, {}), ErrorCode::unsupported);
    DataBurnOptions appendable;
    appendable.keep_appendable = true;
    bd_re.blank = false;
    EXPECT_EQ(refused(bd_re, 10, appendable), ErrorCode::invalid_argument);

    BurnerState rom;
    rom.profile = profile::dvd_rom;
    EXPECT_EQ(refused(rom, 10, {}), ErrorCode::unsupported);

    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    int calls = 0;
    auto report = write_data_disc(drive, 1000, data_source(), quick(), [&](dc::f64) { return ++calls < 5; });
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
    EXPECT_TRUE(state->synced);
}

/// Checks the profile tables, GET CONFIGURATION, RESERVE TRACK and FORMAT UNIT.
TEST(DataBurn, Commands) {
    using dc::cd::MediaFamily;
    EXPECT_EQ(dc::cd::media_family(profile::cd_rw), MediaFamily::cd);
    EXPECT_EQ(dc::cd::media_family(profile::dvd_plus_r_dl), MediaFamily::dvd);
    EXPECT_EQ(dc::cd::media_family(profile::bd_re), MediaFamily::bd);
    EXPECT_EQ(dc::cd::media_family(0x0050), MediaFamily::none);
    EXPECT_STREQ(dc::cd::profile_name(profile::dvd_plus_r_dl), "DVD+R DL");
    EXPECT_STREQ(dc::cd::profile_name(0x1234), "Unknown media");
    EXPECT_EQ(dc::cd::write_model(profile::dvd_ram), WriteModel::overwrite);
    EXPECT_EQ(dc::cd::write_model(profile::cd_rom), WriteModel::read_only);

    const auto config = dc::cd::get_configuration_cdb(0, 8);
    EXPECT_EQ(config.size, 10U);
    EXPECT_EQ(config.bytes[0], 0x46);
    EXPECT_EQ(config.bytes[1], 0x02);
    EXPECT_EQ(config.bytes[8], 8);
    const std::vector<u8> header{0, 0, 0, 4, 0, 0, 0x00, 0x2B};
    EXPECT_EQ(dc::cd::parse_current_profile(header).value(), profile::dvd_plus_r_dl);
    EXPECT_FALSE(dc::cd::parse_current_profile(std::span<const u8>(header).first(7)).ok());

    const auto reserve = dc::cd::reserve_track_cdb(0x01020304);
    EXPECT_EQ(reserve.bytes[0], 0x53);
    EXPECT_EQ(reserve.bytes[5], 0x01);
    EXPECT_EQ(reserve.bytes[8], 0x04);
    const auto format = dc::cd::format_unit_cdb();
    EXPECT_EQ(format.size, 6U);
    EXPECT_EQ(format.bytes[1], 0x11);

    std::vector<u8> page(20, 0);
    page[0] = 0x05;
    EXPECT_TRUE(dc::cd::apply_data_write_parameters(page, {}).ok());
    EXPECT_EQ(page[2], 0x41);
    EXPECT_EQ(page[3], 0x04);
    EXPECT_EQ(page[4], 0x08);
    page[0] = 0x2A;
    EXPECT_FALSE(dc::cd::apply_data_write_parameters(page, {}).ok());
}

/// Reads the written sectors back with READ (10), and fails on a sector that cannot be read.
TEST(DataBurn, ReadsBack) {
    auto state = std::make_shared<BurnerState>();
    state->profile = profile::dvd_plus_r;
    state->last_lead_out = 2295104;
    auto drive = make_drive(state);
    ASSERT_TRUE(write_data_disc(drive, 20, data_source(), quick()).ok());
    std::vector<u8> sectors(3 * 2048);
    ASSERT_TRUE(drive.read_data(4, 3, sectors).ok());
    for (usize b = 0; b < sectors.size(); ++b) {
        ASSERT_EQ(sectors[b], data_byte(4 * 2048 + static_cast<s64>(b))) << b;
    }
    const auto read = dc::cd::read10_cdb(0x10203, 3);
    EXPECT_EQ(read.bytes[0], 0x28);
    EXPECT_EQ(read.bytes[3], 0x01);
    EXPECT_EQ(read.bytes[8], 3);
    EXPECT_EQ(drive.read_data(0, 4, sectors).error().code, ErrorCode::invalid_argument);
    state->bad_reads.insert(5);
    EXPECT_FALSE(drive.read_data(4, 3, sectors).ok());
}

}  // namespace
