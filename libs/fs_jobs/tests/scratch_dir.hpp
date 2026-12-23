// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// A new empty folder in the temporary folder, for one test or one benchmark. It has no test framework in it, so the
/// benchmarks can use it too.

#include <filesystem>
#include <string>
#include <system_error>

namespace dc::fs_jobs::test {

/// A new empty folder in the temporary folder. The folder and its files are removed at the end.
class ScratchDir {
public:
    /// Makes the folder with the name in the temporary folder. It removes an old folder with the same name first.
    explicit ScratchDir(const std::string& name) : path_(std::filesystem::temp_directory_path() / name) {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
    }

    /// Removes the folder.
    ~ScratchDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    ScratchDir(ScratchDir&&) = delete;
    ScratchDir& operator=(ScratchDir&&) = delete;

    /// Gives the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

}  // namespace dc::fs_jobs::test
