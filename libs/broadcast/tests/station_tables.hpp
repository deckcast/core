// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the tests that use the tables of a station.

#include "db_test_util.hpp"
#include "server_env.hpp"

namespace dc::broadcast::test {

/// Runs a test on one back end. The tables of the station go away before the test.
class StationTest : public db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    StationTest()
        : BackendTest({"broadcast_recording", "broadcast_campaign_advert", "broadcast_campaign", "broadcast_alarm",
                       "broadcast_as_run", "broadcast_rundown_item", "broadcast_category_weight",
                       "broadcast_channel_rules", "broadcast_show_wheel", "broadcast_clock_slot",
                       "broadcast_clockwheel", "broadcast_show_change", "broadcast_show_time", "broadcast_show",
                       "broadcast_channel", "dc_schema_version", "dc_module_version", "dc_change"}) {}
};

}  // namespace dc::broadcast::test
