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

using db::test::all_backends;
using db::test::backend_name;

/// Runs a test on one back end (see db::test::BackendTest), and removes the library tables first.
class BackendTest : public db::test::BackendTest {
protected:
    /// Names the library tables.
    BackendTest()
        : db::test::BackendTest({"track_fingerprint_key", "track_fingerprint", "cue_point", "beat_marker",
                                 "playlist_entry", "crate_track", "play_stats", "play_log", "play_history", "playlist",
                                 "crate", "track", "dc_schema_version", "dc_module_version", "dc_change"}) {}

    /// Opens the library, and fails the test when that fails. On SQLite, each call gives a new
    /// library in memory.
    [[nodiscard]] std::unique_ptr<Library> open_library() const {
        auto lib = Library::open(config_);
        EXPECT_TRUE(lib.ok()) << (lib.ok() ? "" : lib.error().message);
        return lib.ok() ? std::move(lib).value() : nullptr;
    }
};

}  // namespace dc::library::test
