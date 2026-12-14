// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_library tests.

#include <deckcast/library/library.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "server_env.hpp"

namespace dc::library::test {

/// Opens a library in memory, and fails the test when that fails.
inline std::unique_ptr<Library> open_memory() {
    auto lib = Library::open(db::Config{});
    EXPECT_TRUE(lib.ok()) << (lib.ok() ? "" : lib.error().message);
    return lib.ok() ? std::move(lib).value() : nullptr;
}

/// Makes a track with a path, a title and an artist.
inline Track make_track(const std::string& path, const std::string& title, const std::string& artist) {
    Track t;
    t.path = path;
    t.title = title;
    t.artist = artist;
    return t;
}

/// Adds a track and gives its ID, or 0 after a test failure.
inline TrackId add(Library& lib, const std::string& path, const std::string& title = "Title",
                   const std::string& artist = "Artist") {
    auto id = lib.add_track(make_track(path, title, artist));
    EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
    return id.ok() ? id.value() : 0;
}

/// Gives the name of a back end for the test names.
inline std::string backend_name(const ::testing::TestParamInfo<db::Backend>& param_info) {
    switch (param_info.param) {
        case db::Backend::sqlite: return "Sqlite";
        case db::Backend::mysql: return "MySql";
        case db::Backend::postgresql: return "PostgreSql";
        case db::Backend::sqlserver: return "SqlServer";
        case db::Backend::firebird: return "Firebird";
    }
    return "Unknown";
}

/// The back ends of the library tests.
inline auto all_backends() {
    return ::testing::Values(db::Backend::sqlite, db::Backend::mysql, db::Backend::postgresql, db::Backend::sqlserver,
                             db::Backend::firebird);
}

/// Runs a test on one back end: SQLite in memory, or a test server that an environment variable
/// names (see server_env.hpp). The test is skipped when the build or the environment does not have
/// the back end. On a server, the set-up removes the library tables, so that each test starts empty.
class BackendTest : public ::testing::TestWithParam<db::Backend> {
protected:
    /// Gets the configuration and removes the tables of an earlier run.
    void SetUp() override {
        if (GetParam() == db::Backend::sqlite) {
            return;
        }
        if (!db::has_backend(GetParam())) {
            GTEST_SKIP() << db::to_string(GetParam()) << " is not in this build.";
        }
        const auto text = db::test::environment(db::test::variable_of(GetParam()));
        if (!text) {
            GTEST_SKIP() << "Set " << db::test::variable_of(GetParam()) << " to run this test.";
        }
        config_ = db::test::parse_config(GetParam(), *text);
        auto connection = db::Connection::open(config_);
        ASSERT_TRUE(connection.ok()) << connection.error().message;
        for (const char* table : {"track_fingerprint_key", "track_fingerprint", "cue_point", "beat_marker",
                                  "playlist_entry", "crate_track", "play_stats", "play_log", "play_history", "playlist",
                                  "crate", "track", "dc_schema_version", "dc_module_version", "dc_change"}) {
            auto dropped = connection.value()->execute(db::test::drop_sql(GetParam(), table));
            ASSERT_TRUE(dropped.ok()) << table << ": " << dropped.error().message;
        }
    }

    /// Opens the library, and fails the test when that fails. On SQLite, each call gives a new
    /// library in memory.
    [[nodiscard]] std::unique_ptr<Library> open_library() const {
        auto lib = Library::open(config_);
        EXPECT_TRUE(lib.ok()) << (lib.ok() ? "" : lib.error().message);
        return lib.ok() ? std::move(lib).value() : nullptr;
    }

    db::Config config_;  ///< The configuration of the back end.
};

}  // namespace dc::library::test
