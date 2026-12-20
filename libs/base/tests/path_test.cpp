// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>

#include <gtest/gtest.h>

namespace {

/// Checks that UTF-8 text survives the conversion to a path and back.
TEST(Path, RoundTripsUtf8) {
    const std::string name = "Bj\xC3\xB6rk - J\xC3\xB3ga \xE2\x99\xAB.flac";
    const std::filesystem::path p = dc::path_from_utf8(name);
    EXPECT_EQ(dc::path_to_utf8(p), name);
    EXPECT_EQ(dc::path_to_utf8(p.extension()), ".flac");
}

/// Checks that the extension is in lower case, with its dot, and that the other letters stay.
TEST(Path, LowerExtension) {
    EXPECT_EQ(dc::lower_extension("Disc.ISO"), ".iso");
    EXPECT_EQ(dc::lower_extension("folder.D/Track.Flac"), ".flac");
    EXPECT_EQ(dc::lower_extension(dc::path_from_utf8("\xC3\x84lbum.\xC3\x84WAV")), ".\xC3\x84wav");
    EXPECT_EQ(dc::lower_extension("README"), "");
}

/// Checks that an empty text gives an empty path.
TEST(Path, Empty) {
    EXPECT_TRUE(dc::path_from_utf8("").empty());
    EXPECT_EQ(dc::path_to_utf8({}), "");
}

}  // namespace
