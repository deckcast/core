// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_exchange tests.

#include <deckcast/library/library.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

namespace dc::exchange::test {

/// Opens a library in memory, and fails the test when that fails.
inline std::unique_ptr<library::Library> open_library(std::string_view origin = "test") {
    auto lib = library::Library::open(db::Config{}, origin);
    EXPECT_TRUE(lib.ok()) << (lib.ok() ? "" : lib.error().message);
    return lib.ok() ? std::move(lib).value() : nullptr;
}

/// A new empty folder in the temporary folder. The destructor removes it.
class TempFolder {
public:
    /// Makes the folder with a name that is unique to the test.
    explicit TempFolder(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("dc_exchange_test_" + name)) {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
    }

    /// Removes the folder and its files.
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    /// Gives the path of the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

}  // namespace dc::exchange::test
