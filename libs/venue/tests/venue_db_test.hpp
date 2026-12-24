// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The fixture of the dc_venue tests that use a database.

#include <deckcast/venue/night_store.hpp>

#include "db_test_util.hpp"
#include "night_test_util.hpp"
#include "server_env.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <thread>
#include <utility>

namespace dc::venue::test {

/// Opens a store and stops the test when that fails.
template <class Store>
std::unique_ptr<Store> open_store(const db::Config& config, const char* origin) {
    auto store = Store::open(config, origin);
    EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
    return store.ok() ? std::move(store).value() : nullptr;
}

/// Runs a function on two threads at the same time, one time with each argument, and gives how many of them gave true.
template <class Store, class Function>
int count_winners(Store& first, Store& second, Function&& function) {
    std::atomic<int> waiting{2};
    const auto run = [&](Store& store, bool& won) {
        for (--waiting; waiting > 0;) {
            std::this_thread::yield();
        }
        won = function(store);
    };
    bool first_won = false;
    bool second_won = false;
    std::thread other([&] { run(second, second_won); });
    run(first, first_won);
    other.join();
    return int{first_won} + int{second_won};
}

/// Runs a test on one back end with the tables of dc_venue. SQLite uses a file, so that a test can open more than one
/// store.
class VenueTest : public db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    VenueTest()
        : BackendTest({"venue_series_night", "venue_series", "venue_turns", "venue_song", "venue_singer",
                       "venue_handover", "venue_moment", "venue_block", "venue_night", "dc_schema_version",
                       "dc_module_version", "dc_change"}) {}

    /// Sets the file for SQLite.
    void SetUp() override {
        config_.file = file_.path();
        BackendTest::SetUp();
    }

private:
    db::test::TempDatabase file_{"venue"};
};

}  // namespace dc::venue::test
