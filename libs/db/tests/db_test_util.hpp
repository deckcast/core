// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_db tests. The tests of the screen libraries use them too.

#include "database_file.hpp"

#include <deckcast/db/connection.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>

namespace dc::db::test {

/// Gives the names of the suite and the test that runs, for use in a file name. It gives no text outside a test.
inline std::string running_test_name() {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    if (info == nullptr) {
        return {};
    }
    std::string name = std::string("_") + info->test_suite_name() + "_" + info->name();
    std::ranges::replace(name, '/', '_');  // Tests with parameters have a "/" in their names.
    return name;
}

/// A database file of one test. The file also has the name of the test, because ctest can run more than one test at the
/// same time.
class TempDatabase : public DatabaseFile {
public:
    /// Takes a name that is unique in the test.
    explicit TempDatabase(std::filesystem::path name) : DatabaseFile(name += running_test_name()) {}
};

/// Opens a private database in memory, and stops the test when that fails.
inline std::unique_ptr<Connection> open_memory() {
    auto c = Connection::open(Config{});
    EXPECT_TRUE(c.ok()) << (c.ok() ? "" : c.error().message);
    return c.ok() ? std::move(c).value() : nullptr;
}

}  // namespace dc::db::test
