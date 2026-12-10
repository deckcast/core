// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/object/credentials.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace dc::object {
namespace {

/// Sets an environment variable for this process, or removes it when the value is null.
void set_variable(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value == nullptr ? "" : value);
#else
    if (value == nullptr) {
        unsetenv(name);
    } else {
        setenv(name, value, 1);
    }
#endif
}

/// Writes a credential file that only this account can read.
std::filesystem::path write_file(const std::string& name, const std::string& text) {
    const auto file = std::filesystem::temp_directory_path() / name;
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
    }
    std::error_code ec;
    std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace, ec);
    return file;
}

/// The variable names use the profile in upper case, with "_" for other characters.
TEST(Credentials, VariablePrefix) {
    EXPECT_EQ(profile_variable_prefix("media"), "DECKCAST_S3_MEDIA_");
    EXPECT_EQ(profile_variable_prefix("nas-2.backup"), "DECKCAST_S3_NAS_2_BACKUP_");
}

/// The keys come from the variables of the profile, and load_credentials() uses them first.
TEST(Credentials, Environment) {
    set_variable("DECKCAST_S3_DC_TEST_ENV_ACCESS_KEY_ID", "id");
    set_variable("DECKCAST_S3_DC_TEST_ENV_SECRET_ACCESS_KEY", "secret");
    set_variable("DECKCAST_S3_DC_TEST_ENV_SESSION_TOKEN", "token");
    auto keys = credentials_from_environment("dc-test-env");
    ASSERT_TRUE(keys.ok()) << keys.error().message;
    EXPECT_EQ(keys.value().access_key_id, "id");
    EXPECT_EQ(keys.value().secret_access_key, "secret");
    EXPECT_EQ(keys.value().session_token, "token");
    EXPECT_TRUE(load_credentials("dc-test-env").ok());
    set_variable("DECKCAST_S3_DC_TEST_ENV_SECRET_ACCESS_KEY", nullptr);
    EXPECT_EQ(credentials_from_environment("dc-test-env").error().code, ErrorCode::not_found);
    set_variable("DECKCAST_S3_DC_TEST_ENV_ACCESS_KEY_ID", nullptr);
    set_variable("DECKCAST_S3_DC_TEST_ENV_SESSION_TOKEN", nullptr);
    EXPECT_EQ(load_credentials("dc-test-env-missing").error().code, ErrorCode::not_found);
    EXPECT_EQ(load_credentials("").error().code, ErrorCode::invalid_argument);
}

/// The credential file gives the keys of a profile, and refuses a bad file.
TEST(Credentials, File) {
    const auto file = write_file("dc_object_credentials_test.json",
                                 R"({"media": {"access_key_id": "a", "secret_access_key": "s"},
                                     "partial": {"access_key_id": "a"}, "text": "x"})");
    auto keys = credentials_from_file(file, "media");
    ASSERT_TRUE(keys.ok()) << keys.error().message;
    EXPECT_EQ(keys.value().access_key_id, "a");
    EXPECT_EQ(keys.value().secret_access_key, "s");
    EXPECT_TRUE(keys.value().session_token.empty());
    EXPECT_EQ(credentials_from_file(file, "other").error().code, ErrorCode::not_found);
    EXPECT_EQ(credentials_from_file(file, "partial").error().code, ErrorCode::parse);
    EXPECT_EQ(credentials_from_file(file, "text").error().code, ErrorCode::parse);
    EXPECT_EQ(credentials_from_file(file.string() + ".missing", "media").error().code, ErrorCode::not_found);
    const auto bad = write_file("dc_object_credentials_bad.json", "[1, 2");
    EXPECT_EQ(credentials_from_file(bad, "media").error().code, ErrorCode::parse);
#ifndef _WIN32
    std::filesystem::permissions(file, std::filesystem::perms::group_read, std::filesystem::perm_options::add);
    EXPECT_EQ(credentials_from_file(file, "media").error().code, ErrorCode::invalid_argument);
#endif
    std::error_code ec;
    std::filesystem::remove(file, ec);
    std::filesystem::remove(bad, ec);
}

}  // namespace
}  // namespace dc::object
