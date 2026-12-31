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

#include <memory>
#include <utility>

namespace dc::venue::test {

/// Opens a store and stops the test when that fails.
template <class Store>
std::unique_ptr<Store> open_store(const db::Config& config, const char* origin) {
    auto store = Store::open(config, origin);
    EXPECT_TRUE(store.ok()) << (store.ok() ? "" : store.error().message);
    return store.ok() ? std::move(store).value() : nullptr;
}

using db::test::count_winners;

/// Runs a test on one back end with the tables of dc_venue. SQLite uses a file, so that a test can open more than one
/// store.
class VenueTest : public db::test::BackendTest {
protected:
    /// Names the tables, the children first.
    VenueTest()
        : BackendTest({"venue_quiz_answer", "venue_quiz_question", "venue_quiz_round", "venue_message", "venue_phone",
                       "venue_series_night", "venue_series", "venue_turns", "venue_song", "venue_singer",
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
