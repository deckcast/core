// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive_tools.hpp>
#include <deckcast/cd/mmc.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <utility>
#include <vector>

#include "emulated_burner.hpp"

namespace {

using dc::ErrorCode;
using dc::u16;
using dc::u32;
using dc::u8;
using dc::usize;
using dc::cd::test::BurnerState;
using dc::cd::test::make_drive;
namespace cd = dc::cd;
namespace profile = dc::cd::profile;

/// Gives burn options with no waits.
cd::BurnOptions quick() {
    cd::BurnOptions options;
    options.poll_interval = std::chrono::milliseconds(0);
    return options;
}

/// Makes the command blocks of the drive tools.
TEST(DriveTools, Commands) {
    EXPECT_EQ(cd::rezero_unit_cdb().bytes[0], 0x01);
    EXPECT_EQ(cd::rezero_unit_cdb().size, 6U);
    const auto lock = cd::prevent_allow_medium_removal_cdb(true);
    EXPECT_EQ(lock.bytes[0], 0x1E);
    EXPECT_EQ(lock.bytes[4], 0x01);
    EXPECT_EQ(cd::prevent_allow_medium_removal_cdb(false).bytes[4], 0x00);
    const auto features = cd::get_all_features_cdb(0, 300);
    EXPECT_EQ(features.bytes[0], 0x46);
    EXPECT_EQ(features.bytes[1], 0x00);
    EXPECT_EQ(features.bytes[7], 0x01);
    EXPECT_EQ(features.bytes[8], 0x2C);
    const auto report = cd::report_key_cdb(0x08, 8);
    EXPECT_EQ(report.bytes[0], 0xA4);
    EXPECT_EQ(report.bytes[9], 8);
    EXPECT_EQ(report.bytes[10], 0x08);
    const auto send = cd::send_key_cdb(0x06, 8);
    EXPECT_EQ(send.bytes[0], 0xA3);
    EXPECT_EQ(send.bytes[10], 0x06);
    EXPECT_EQ(cd::read_format_capacities_cdb(12).bytes[0], 0x23);
    EXPECT_EQ(cd::region_list(2), (std::vector<u8>{0, 6, 0, 0, 0xFD, 0, 0, 0}));
    EXPECT_STREQ(cd::loading_mechanism_name(1), "Tray");
    EXPECT_STREQ(cd::loading_mechanism_name(3), "Unknown");
}

/// Sends REZERO UNIT, locks and unlocks the tray, reads the lock in page 2Ah, and synchronizes the cache.
TEST(DriveTools, TrayAndCache) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    ASSERT_TRUE(cd::rezero(drive).ok());
    EXPECT_TRUE(state->rezeroed);
    ASSERT_TRUE(cd::lock_tray(drive, true).ok());
    EXPECT_TRUE(state->tray_locked);
    auto caps = cd::read_capabilities(drive);
    ASSERT_TRUE(caps.ok()) << caps.error().message;
    EXPECT_TRUE(caps.value().locked);
    ASSERT_TRUE(cd::lock_tray(drive, false).ok());
    EXPECT_FALSE(state->tray_locked);
    state->busy_polls = 2;
    ASSERT_TRUE(cd::synchronize_cache(drive, quick()).ok());
    EXPECT_TRUE(state->synced);
    EXPECT_EQ(state->pending_busy, 0);
}

/// Reads the profile list and the capabilities page of the drive.
TEST(DriveTools, ProfilesAndCapabilities) {
    auto state = std::make_shared<BurnerState>();
    state->profile = profile::dvd_plus_r;
    auto drive = make_drive(state);
    auto profiles = cd::read_profiles(drive);
    ASSERT_TRUE(profiles.ok()) << profiles.error().message;
    ASSERT_EQ(profiles.value().size(), state->profiles.size());
    int current = 0;
    for (usize i = 0; i < profiles.value().size(); ++i) {
        EXPECT_EQ(profiles.value()[i].number, state->profiles[i]);
        current += profiles.value()[i].current ? 1 : 0;
        EXPECT_EQ(profiles.value()[i].current, state->profiles[i] == profile::dvd_plus_r);
    }
    EXPECT_EQ(current, 1);
    EXPECT_FALSE(cd::parse_profile_list(std::vector<u8>(12, 0)).ok());

    auto caps = cd::read_capabilities(drive);
    ASSERT_TRUE(caps.ok()) << caps.error().message;
    const auto& c = caps.value();
    EXPECT_TRUE(c.read_cd_r && c.read_cd_rw && c.read_dvd_rom && c.read_dvd_r && c.read_dvd_ram);
    EXPECT_TRUE(c.write_cd_r && c.write_cd_rw && c.test_write && c.write_dvd_r);
    EXPECT_FALSE(c.write_dvd_ram);
    EXPECT_TRUE(c.multisession && c.cd_da_commands && c.accurate_stream && c.c2_pointers && c.reads_isrc);
    EXPECT_TRUE(c.rw_subchannel && c.rw_deinterleaved);
    EXPECT_FALSE(c.reads_upc);
    EXPECT_TRUE(c.lockable && c.ejectable);
    EXPECT_FALSE(c.locked);
    EXPECT_EQ(c.loading_mechanism, 1);
    EXPECT_EQ(c.buffer_kb, 2048U);
    EXPECT_EQ(c.write_speed_kbps, 7056U);
    EXPECT_EQ(c.write_speeds, (std::vector<u32>{7056, 3528}));
    EXPECT_FALSE(cd::parse_capabilities(std::vector<u8>(20, 0)).ok());
}

/// Closes a track, a session and the disc with the close function of each media.
TEST(DriveTools, Close) {
    const std::pair<u16, int> cases[] = {
        {profile::cd_r, 2}, {profile::dvd_plus_r, 5}, {profile::dvd_plus_r_dl, 5}, {profile::bd_r_sequential, 6}};
    for (const auto& [kind, finalize] : cases) {
        auto state = std::make_shared<BurnerState>();
        state->profile = kind;
        auto drive = make_drive(state);
        ASSERT_TRUE(cd::close_disc(drive, cd::CloseTarget::track, 3, quick()).ok());
        ASSERT_TRUE(cd::close_disc(drive, cd::CloseTarget::session, 3, quick()).ok());
        ASSERT_TRUE(cd::close_disc(drive, cd::CloseTarget::disc, 0, quick()).ok());
        EXPECT_TRUE(state->error.empty()) << state->error;
        EXPECT_EQ(state->closes, (std::vector<std::pair<int, int>>{{1, 3}, {2, 0}, {finalize, 0}})) << kind;
    }
}

/// Reads the region of the drive, sets a new region, refuses a bad region and a drive with no changes
/// left, and reads the refusal of a drive without regions.
TEST(DriveTools, Region) {
    auto state = std::make_shared<BurnerState>();
    auto drive = make_drive(state);
    auto region = cd::read_region(drive);
    ASSERT_TRUE(region.ok()) << region.error().message;
    EXPECT_EQ(region.value().region(), 1);
    EXPECT_EQ(region.value().type, 1);
    EXPECT_EQ(region.value().user_changes, 4);
    EXPECT_EQ(region.value().vendor_resets, 4);
    EXPECT_TRUE(region.value().rpc2);

    ASSERT_TRUE(cd::set_region(drive, 2).ok());
    EXPECT_EQ(state->region_sent, cd::region_list(2));
    region = cd::read_region(drive);
    ASSERT_TRUE(region.ok());
    EXPECT_EQ(region.value().region(), 2);
    EXPECT_EQ(region.value().user_changes, 3);

    EXPECT_EQ(cd::set_region(drive, 0).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(cd::set_region(drive, 9).error().code, ErrorCode::invalid_argument);
    state->region_changes = 0;
    EXPECT_EQ(cd::set_region(drive, 3).error().code, ErrorCode::conflict);
    EXPECT_EQ(cd::read_region(drive).value().type, 3);
    state->regions = false;
    EXPECT_FALSE(cd::read_region(drive).ok());

    cd::RegionState none;
    EXPECT_EQ(none.region(), 0);
    none.region_mask = 0x00;
    EXPECT_EQ(none.region(), 0);
    EXPECT_FALSE(cd::parse_region_state(std::vector<u8>(7)).ok());
}

/// Formats a new BD-RE (type 30h, quick certification), a formatted BD-RE (quick reformat) and a BD-RE
/// without spare areas (type 31h), and refuses other media.
TEST(DriveTools, FormatBdRe) {
    auto state = std::make_shared<BurnerState>();
    state->profile = profile::bd_re;
    auto drive = make_drive(state);
    auto capacities = cd::read_format_capacities(drive);
    ASSERT_TRUE(capacities.ok()) << capacities.error().message;
    EXPECT_EQ(capacities.value().current_blocks, 12219392U);
    EXPECT_EQ(capacities.value().descriptor_type, 1);
    ASSERT_EQ(capacities.value().formats.size(), 2U);
    EXPECT_EQ(capacities.value().formats[0].format_type, 0x30);
    EXPECT_EQ(capacities.value().formats[0].blocks, 11826176U);
    EXPECT_EQ(capacities.value().formats[0].parameter, 0x3000U);

    ASSERT_TRUE(cd::format_bd_re(drive, cd::BdFormat::spare, quick()).ok());
    EXPECT_EQ(state->format_list,
              (std::vector<u8>{0, 0x02, 0, 8, 0x00, 0xB4, 0x74, 0x00, (0x30 << 2) | 0x03, 0x00, 0x30, 0x00}));
    state->bd_formatted = true;
    ASSERT_TRUE(cd::format_bd_re(drive, cd::BdFormat::spare, quick()).ok());
    EXPECT_EQ(state->format_list[8], 0x30 << 2);
    ASSERT_TRUE(cd::format_bd_re(drive, cd::BdFormat::no_spare, quick()).ok());
    EXPECT_EQ(state->format_list[8], 0x31 << 2);
    EXPECT_EQ(state->format_list[4], 0x00);
    EXPECT_EQ(state->format_list[5], 0xBA);

    state->profile = profile::dvd_plus_rw;
    EXPECT_EQ(cd::format_bd_re(drive, cd::BdFormat::spare, quick()).error().code, ErrorCode::unsupported);
    EXPECT_FALSE(cd::parse_format_capacities(std::vector<u8>(11)).ok());
}

}  // namespace
