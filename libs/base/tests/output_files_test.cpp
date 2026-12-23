// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/output_files.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

/// Gives each test an empty folder.
class OutputFilesTest : public ::testing::Test {
protected:
    /// Makes the folder of the test.
    void SetUp() override {
        folder_ = fs::temp_directory_path() /
                  (std::string("dc_output_files_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(folder_);
        fs::create_directories(folder_);
    }

    /// Removes the folder of the test.
    void TearDown() override { fs::remove_all(folder_); }

    /// Writes a text file.
    static void write(const fs::path& file, const std::string& text) { std::ofstream(file, std::ios::binary) << text; }

    /// Reads a text file, or gives an empty text when it does not exist.
    static std::string read(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    fs::path folder_;
};

/// Checks that commit() gives the files their names and that no temporary file stays.
TEST_F(OutputFilesTest, CommitNamesTheFiles) {
    dc::OutputFiles files;
    const auto a = files.add(folder_ / "a.bin");
    const auto b = files.add(folder_ / "b.cue");
    ASSERT_TRUE(a.ok() && b.ok());
    write(a.value(), "one");
    write(b.value(), "two");
    EXPECT_FALSE(fs::exists(folder_ / "a.bin"));
    ASSERT_TRUE(files.commit().ok());
    EXPECT_EQ(read(folder_ / "a.bin"), "one");
    EXPECT_EQ(read(folder_ / "b.cue"), "two");
    EXPECT_FALSE(fs::exists(a.value()));
    EXPECT_EQ(files.size(), 0U);
}

/// Checks that the destructor removes a file that was not committed and keeps the old file.
TEST_F(OutputFilesTest, DestructorRemovesTheParts) {
    write(folder_ / "a.bin", "old");
    fs::path part;
    {
        dc::OutputFiles files;
        const auto a = files.add(folder_ / "a.bin", true);
        ASSERT_TRUE(a.ok());
        part = a.value();
        write(part, "new");
    }
    EXPECT_FALSE(fs::exists(part));
    EXPECT_EQ(read(folder_ / "a.bin"), "old");
}

/// Checks that a file that exists is replaced only with overwrite.
TEST_F(OutputFilesTest, Overwrite) {
    write(folder_ / "a.bin", "old");
    dc::OutputFiles files;
    const auto refused = files.add(folder_ / "a.bin");
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, dc::ErrorCode::conflict);
    const auto a = files.add(folder_ / "a.bin", true);
    ASSERT_TRUE(a.ok());
    write(a.value(), "new");
    ASSERT_TRUE(files.commit().ok());
    EXPECT_EQ(read(folder_ / "a.bin"), "new");
}

/// Checks that a file that appears during the work stops the commit before the first rename.
TEST_F(OutputFilesTest, FileThatAppearsStopsTheCommit) {
    dc::OutputFiles files;
    const auto a = files.add(folder_ / "a.bin");
    const auto b = files.add(folder_ / "b.bin");
    ASSERT_TRUE(a.ok() && b.ok());
    write(a.value(), "one");
    write(b.value(), "two");
    write(folder_ / "b.bin", "other");
    const auto saved = files.commit();
    ASSERT_FALSE(saved.ok());
    EXPECT_EQ(saved.error().code, dc::ErrorCode::conflict);
    EXPECT_FALSE(fs::exists(folder_ / "a.bin"));
    EXPECT_FALSE(fs::exists(a.value()));
    EXPECT_FALSE(fs::exists(b.value()));
    EXPECT_EQ(read(folder_ / "b.bin"), "other");
}

/// Checks that a missing temporary file gives io, and that the same path cannot be added two times.
TEST_F(OutputFilesTest, Failures) {
    dc::OutputFiles files;
    ASSERT_TRUE(files.add(folder_ / "a.bin").ok());
    const auto again = files.add(folder_ / "a.bin");
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, dc::ErrorCode::invalid_argument);
    const auto saved = files.commit();
    ASSERT_FALSE(saved.ok());
    EXPECT_EQ(saved.error().code, dc::ErrorCode::io);
    EXPECT_EQ(files.size(), 0U);
}

}  // namespace
