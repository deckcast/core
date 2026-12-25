// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A database file for a test or a benchmark. The screen libraries use it too.

#include <deckcast/db/connection.hpp>

#include <filesystem>
#include <system_error>

namespace dc::db::test {

/// A database file in the temporary folder. The destructor removes it and its WAL files.
class TempDatabase {
public:
    /// Takes a name that is unique to the test.
    explicit TempDatabase(const std::filesystem::path& name) : path_(std::filesystem::temp_directory_path()) {
        std::filesystem::path file("dc_db_test_");
        file += name;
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

}  // namespace dc::db::test
