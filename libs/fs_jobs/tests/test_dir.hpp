// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

#include "scratch_dir.hpp"

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace dc::fs_jobs::test {

/// A new empty folder for one test, named after the running test. The folder and its files are removed at the end.
class TestDir : public ScratchDir {
public:
    /// Makes the folder in the temporary folder, named after the running test.
    TestDir() : ScratchDir(test_name()) {}

private:
    /// Gives the name of the folder: "dc_fs_jobs_", the test suite and the test.
    static std::string test_name() {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        return "dc_fs_jobs_" + std::string(info->test_suite_name()) + "_" + info->name();
    }
};

/// Reads all bytes of a file.
inline std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes bytes to a file, and makes its folders first.
inline void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes text to a file, and makes its folders first.
inline void write_text(const std::filesystem::path& file, std::string_view text) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

}  // namespace dc::fs_jobs::test
