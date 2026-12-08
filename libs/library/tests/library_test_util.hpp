// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_library tests.

#include <deckcast/library/library.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>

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

}  // namespace dc::library::test
