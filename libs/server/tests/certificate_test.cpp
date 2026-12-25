// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/certificate.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace dc::server {
namespace {

/// An empty folder for one test.
class Certificate : public ::testing::Test {
protected:
    /// Removes the folder of an earlier run.
    void SetUp() override { std::filesystem::remove_all(folder_); }

    /// Removes the folder.
    void TearDown() override { std::filesystem::remove_all(folder_); }

    /// Gives a folder that only one test uses, because ctest can run more than one test at the same time.
    static std::filesystem::path test_folder() {
        const std::string test = ::testing::UnitTest::GetInstance()->current_test_info()->name();
        return std::filesystem::temp_directory_path() / ("dc_certificate_" + test);
    }

    std::filesystem::path folder_{test_folder()};  ///< The folder.
};

/// The first start makes the files, and the next start uses the same key.
TEST_F(Certificate, StaysTheSame) {
    ServerSettings settings;
    const auto made = use_own_certificate(settings, folder_ / "tls", "DeckCast Floor");
    ASSERT_TRUE(made.ok()) << made.error().message;
    EXPECT_TRUE(check_certificate(settings).ok());
    const auto key = key_fingerprint(settings.tls_cert);
    ASSERT_TRUE(key.ok()) << key.error().message;
    EXPECT_EQ(key.value().size(), 64U);
#ifndef _WIN32
    using std::filesystem::perms;
    EXPECT_EQ(std::filesystem::status(settings.tls_key).permissions() & (perms::group_all | perms::others_all),
              perms::none);
#endif
    ServerSettings again;
    ASSERT_TRUE(use_own_certificate(again, folder_ / "tls", "DeckCast Floor").ok());
    EXPECT_EQ(key_fingerprint(again.tls_cert).value(), key.value());

    ServerSettings different;
    ASSERT_TRUE(use_own_certificate(different, folder_ / "other", "DeckCast Floor").ok());
    EXPECT_NE(key_fingerprint(different.tls_cert).value(), key.value());
    different.tls_key = settings.tls_key;
    EXPECT_FALSE(check_certificate(different).ok());
}

/// A damaged file gives an error and stays, because a new key would lose the paired screens.
TEST_F(Certificate, DamagedFileStays) {
    std::filesystem::create_directories(folder_);
    std::ofstream(folder_ / "server.crt") << "damaged";
    ServerSettings settings;
    EXPECT_EQ(use_own_certificate(settings, folder_, "x").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(std::filesystem::file_size(folder_ / "server.crt"), 7U);
    EXPECT_FALSE(key_fingerprint(folder_ / "none").ok());
}

}  // namespace
}  // namespace dc::server
