// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_db tests.

#include <deckcast/db/connection.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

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

/// A database file in the temporary folder. The destructor removes it and its WAL files.
class TempDatabase {
public:
    /// Takes a name that is unique in the test. The file also has the name of the test, because ctest can run
    /// more than one test at the same time.
    explicit TempDatabase(const std::filesystem::path& name) : path_(std::filesystem::temp_directory_path()) {
        std::filesystem::path file("dc_db_test_");
        file += name;
        file += running_test_name();
        file += ".sqlite";
        path_ /= file;
        remove();
    }

    /// Removes the files.
    ~TempDatabase() { remove(); }

    TempDatabase(const TempDatabase&) = delete;
    TempDatabase& operator=(const TempDatabase&) = delete;

    /// Gives the path of the database file.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    /// Gives a configuration for the file.
    [[nodiscard]] Config config() const {
        Config c;
        c.file = path_;
        return c;
    }

private:
    /// Removes the database file and the files that SQLite adds next to it.
    void remove() const {
        std::error_code ec;
        for (const char* suffix : {"", "-wal", "-shm", "-journal"}) {
            std::filesystem::path p = path_;
            p += suffix;
            std::filesystem::remove(p, ec);
        }
    }

    std::filesystem::path path_;
};

/// Opens a private database in memory, and stops the test when that fails.
inline std::unique_ptr<Connection> open_memory() {
    auto c = Connection::open(Config{});
    EXPECT_TRUE(c.ok()) << (c.ok() ? "" : c.error().message);
    return c.ok() ? std::move(c).value() : nullptr;
}

}  // namespace dc::db::test
