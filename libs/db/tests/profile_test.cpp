// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/db/profile.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "db_test_util.hpp"

namespace {

using dc::ErrorCode;
using dc::db::Backend;
using dc::db::Profile;

/// Checks that a connection string sets each setting.
TEST(Profile, ConnectionString) {
    auto config = dc::db::parse_connection_string(
        " backend = postgres; host=db.example.org;port=6543;database=deckcast;user=air;password=p=w;"
        "busy_timeout_ms=250;connect_timeout_s=3;trust=1;wal=0;read_only=1;driver=FreeTDS;client=fb.so;file=a.fdb;");
    ASSERT_TRUE(config.ok()) << config.error().message;
    const auto& c = config.value();
    EXPECT_EQ(c.backend, Backend::postgresql);
    EXPECT_EQ(c.host, "db.example.org");
    EXPECT_EQ(c.port, 6543);
    EXPECT_EQ(c.database, "deckcast");
    EXPECT_EQ(c.user, "air");
    EXPECT_EQ(c.password, "p=w");
    EXPECT_EQ(c.busy_timeout.count(), 250);
    EXPECT_EQ(c.connect_timeout.count(), 3);
    EXPECT_TRUE(c.trust_server_certificate);
    EXPECT_FALSE(c.wal);
    EXPECT_TRUE(c.read_only);
    EXPECT_EQ(c.odbc_driver, "FreeTDS");
    EXPECT_EQ(c.firebird_client, std::filesystem::path("fb.so"));
    EXPECT_EQ(c.file, std::filesystem::path("a.fdb"));
}

/// Checks the errors of a connection string.
TEST(Profile, ConnectionStringErrors) {
    EXPECT_EQ(dc::db::parse_connection_string("backend=oracle").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_connection_string("port=70000").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_connection_string("port=12x").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_connection_string("colour=red").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_connection_string("host").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_connection_string("wal=yes").error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(dc::db::parse_connection_string("").ok());
}

/// Checks that the back end names go both ways.
TEST(Profile, BackendNames) {
    for (const Backend b :
         {Backend::sqlite, Backend::mysql, Backend::postgresql, Backend::sqlserver, Backend::firebird}) {
        EXPECT_EQ(dc::db::parse_backend(dc::db::backend_key(b)).value(), b);
    }
    EXPECT_EQ(dc::db::parse_backend("mariadb").value(), Backend::mysql);
    EXPECT_EQ(dc::db::parse_backend("mssql").value(), Backend::sqlserver);
}

/// Checks that a profile goes to JSON and back, and that the JSON has no password.
TEST(Profile, JsonRoundTrip) {
    Profile p;
    p.name = "Studio A";
    p.config.backend = Backend::mysql;
    p.config.host = "10.0.0.5";
    p.config.port = 3307;
    p.config.database = "deckcast";
    p.config.user = "studio_a";
    p.config.password = "secret";
    p.config.busy_timeout = std::chrono::milliseconds(800);
    p.password_env = "DC_PW";
    const std::string json = dc::db::profile_to_json(p);
    EXPECT_EQ(json.find("secret"), std::string::npos);
    EXPECT_EQ(json.find("\"wal\""), std::string::npos);  // Default values are left out.
    auto back = dc::db::parse_profile(json);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().name, "Studio A");
    EXPECT_EQ(back.value().config.backend, Backend::mysql);
    EXPECT_EQ(back.value().config.host, "10.0.0.5");
    EXPECT_EQ(back.value().config.port, 3307);
    EXPECT_EQ(back.value().config.database, "deckcast");
    EXPECT_EQ(back.value().config.user, "studio_a");
    EXPECT_EQ(back.value().config.password, "");
    EXPECT_EQ(back.value().config.busy_timeout.count(), 800);
    EXPECT_EQ(back.value().password_env, "DC_PW");
}

/// Checks that a profile with a password or a bad value is refused.
TEST(Profile, JsonErrors) {
    EXPECT_EQ(dc::db::parse_profile(R"({"backend":"mysql","password":"x"})").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_profile(R"({"backend":"db2"})").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(dc::db::parse_profile(R"({"port":"high"})").error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(dc::db::parse_profile("{not json").ok());
    // Keys of newer programs are kept out, not refused.
    EXPECT_TRUE(dc::db::parse_profile(R"({"backend":"sqlite","pool_size":4})").ok());
}

/// Checks save, load, the password file and open_profile() with a SQLite file in a new folder.
TEST(Profile, SaveLoadAndOpen) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_db_profile_test";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);

    Profile p;
    p.name = "Test";
    p.config.file = folder / "data" / "shared.sqlite";
    p.password_file = folder / "password.txt";
    const auto file = folder / "settings" / "database.json";
    ASSERT_TRUE(dc::db::save_profile(file, p).ok());

    auto loaded = dc::db::load_profile(file);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().config.file, p.config.file);
    EXPECT_EQ(loaded.value().origin, dc::path_to_utf8(file));

    // The password file is missing.
    EXPECT_EQ(dc::db::resolve(loaded.value()).error().code, ErrorCode::not_found);
    {
        std::ofstream out(p.password_file);
        out << "  hunter2 \r\nsecond line\n";
    }
    auto resolved = dc::db::resolve(loaded.value());
    ASSERT_TRUE(resolved.ok());
    EXPECT_EQ(resolved.value().password, "hunter2");

    auto db = dc::db::open_profile(loaded.value());
    ASSERT_TRUE(db.ok()) << db.error().message;
    EXPECT_TRUE(std::filesystem::exists(p.config.file));
    db.value().reset();

    EXPECT_EQ(dc::db::load_profile(folder / "missing.json").error().code, ErrorCode::not_found);
    std::filesystem::remove_all(folder, ec);
}

/// Checks that the default profile is a SQLite file in the data folder.
TEST(Profile, DefaultFile) {
    const auto file = dc::db::default_database_file();
    EXPECT_EQ(file.filename(), std::filesystem::path("deckcast.sqlite"));
    EXPECT_EQ(dc::db::user_profile_path().filename(), std::filesystem::path("database.json"));
}

}  // namespace
