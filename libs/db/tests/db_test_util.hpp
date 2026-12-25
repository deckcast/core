// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_db tests.

#include "temp_database.hpp"

#include <deckcast/db/connection.hpp>

#include <gtest/gtest.h>

#include <memory>

namespace dc::db::test {

/// Opens a private database in memory, and stops the test when that fails.
inline std::unique_ptr<Connection> open_memory() {
    auto c = Connection::open(Config{});
    EXPECT_TRUE(c.ok()) << (c.ok() ? "" : c.error().message);
    return c.ok() ? std::move(c).value() : nullptr;
}

}  // namespace dc::db::test
