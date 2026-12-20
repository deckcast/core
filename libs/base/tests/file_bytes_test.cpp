// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using dc::ErrorCode;
using dc::u64;
using dc::u8;
using dc::usize;

namespace {

/// Writes bytes to a new file in the temporary folder and gives its path.
std::filesystem::path write_temp(const std::string& name, const std::vector<u8>& bytes) {
    const auto path = std::filesystem::temp_directory_path() / ("dc_file_bytes_" + name);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path;
}

/// Gives bytes with a pattern, so that a wrong offset shows.
std::vector<u8> pattern(usize count) {
    std::vector<u8> bytes(count);
    for (usize i = 0; i < count; ++i) {
        bytes[i] = static_cast<u8>((i * 31U) ^ (i >> 8U));
    }
    return bytes;
}

}  // namespace

/// The bytes in memory are the bytes of the file, across more than one chunk.
TEST(FileBytes, ReadsAllChunks) {
    const auto bytes = pattern(10'000);
    const auto path = write_temp("chunks", bytes);
    dc::ReadFileOptions options;
    options.chunk_bytes = 4096;
    u64 last_done = 0;
    int calls = 0;
    options.progress = [&](u64 done, u64 total) {
        EXPECT_EQ(total, bytes.size());
        EXPECT_GT(done, last_done);
        last_done = done;
        ++calls;
    };
    auto read = dc::read_file_bytes(path, options);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(*read.value(), bytes);
    EXPECT_EQ(calls, 3);
    std::filesystem::remove(path);
}

/// An empty file gives no bytes and no error.
TEST(FileBytes, EmptyFile) {
    const auto path = write_temp("empty", {});
    auto read = dc::read_file_bytes(path);
    ASSERT_TRUE(read);
    EXPECT_TRUE(read.value()->empty());
    std::filesystem::remove(path);
}

/// A missing file gives not_found. The audio of a removed drive gives this error.
TEST(FileBytes, MissingFile) {
    auto read = dc::read_file_bytes(std::filesystem::temp_directory_path() / "dc_file_bytes_not_there.bin");
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code, ErrorCode::not_found);
}

/// A file larger than the limit gives unsupported.
TEST(FileBytes, TooLarge) {
    const auto path = write_temp("large", pattern(100));
    dc::ReadFileOptions options;
    options.max_bytes = 99;
    auto read = dc::read_file_bytes(path, options);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code, ErrorCode::unsupported);
    std::filesystem::remove(path);
}

/// The cancel flag stops the read.
TEST(FileBytes, Cancel) {
    const auto path = write_temp("cancel", pattern(20'000));
    std::atomic<bool> cancel{false};
    dc::ReadFileOptions options;
    options.chunk_bytes = 4096;
    options.cancel = &cancel;
    options.progress = [&](u64, u64) { cancel = true; };
    auto read = dc::read_file_bytes(path, options);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code, ErrorCode::conflict);
    std::filesystem::remove(path);
}

/// read_whole_file() and read_text_file() give the bytes of a file; a missing file gives not_found.
TEST(FileBytes, ReadsAWholeFile) {
    const auto bytes = pattern(70000);
    const auto path = write_temp("whole", bytes);
    const auto read = dc::read_whole_file(path);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(read.value(), bytes);
    const auto text = dc::read_text_file(path);
    ASSERT_TRUE(text);
    EXPECT_EQ(text.value(), std::string(bytes.begin(), bytes.end()));
    const auto empty = dc::read_text_file(write_temp("whole_empty", {}));
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value().empty());
    const auto missing = dc::read_whole_file(std::filesystem::temp_directory_path() / "dc_file_bytes_none" / "x");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
    std::filesystem::remove(path);
}

/// write_file_atomic() replaces a file, makes its folder when asked, and leaves no temporary file.
TEST(FileBytes, WritesAFileThroughATemporaryFile) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_file_bytes_atomic";
    std::filesystem::remove_all(folder);
    const auto file = folder / "sub" / "a.txt";
    EXPECT_FALSE(dc::write_file_atomic(file, std::string_view("x")));
    ASSERT_TRUE(dc::write_file_atomic(file, std::string_view("first"), true));
    ASSERT_TRUE(dc::write_file_atomic(file, std::string_view("second")));
    EXPECT_EQ(dc::read_text_file(file).value(), "second");
    auto tmp = file;
    tmp += ".tmp";
    EXPECT_FALSE(std::filesystem::exists(tmp));
    const std::vector<u8> bytes{0, 1, 2, 255};
    ASSERT_TRUE(dc::write_file_atomic(file, bytes));
    EXPECT_EQ(dc::read_whole_file(file).value(), bytes);
    std::filesystem::remove_all(folder);
}
