// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/paths.hpp>
#include <deckcast/base/path.hpp>

#include <gtest/gtest.h>

#include <string>

namespace {

using dc::ErrorCode;
using dc::assets::normalize_rel_path;

/// Gives the normal form, or the text "error" when the path is not correct.
std::string normal(std::string_view path) {
    auto out = normalize_rel_path(path);
    return out.ok() ? out.value() : std::string("error");
}

/// Separators, "." names and double separators become the normal form.
TEST(RelPath, NormalForm) {
    EXPECT_EQ(normal("music/a.flac"), "music/a.flac");
    EXPECT_EQ(normal("music\\House\\a.flac"), "music/House/a.flac");
    EXPECT_EQ(normal("./music//./a.flac"), "music/a.flac");
    EXPECT_EQ(normal("music/a.flac/"), "music/a.flac");
    EXPECT_EQ(normal("Músíc/Beyoncé.mp3"), "Músíc/Beyoncé.mp3");
}

/// Paths that break a rule give invalid_argument.
TEST(RelPath, Rules) {
    for (const char* bad : {"", "/music/a.flac", "\\\\nas\\share", "C:/music", "c:music", "smb://nas/a", "../a",
                            "music/../a", ".", "./", "a\tb", "a\x01"}) {
        auto out = normalize_rel_path(bad);
        ASSERT_FALSE(out.ok()) << bad;
        EXPECT_EQ(out.error().code, ErrorCode::invalid_argument) << bad;
    }
    EXPECT_FALSE(normalize_rel_path("bad\xC3(utf8").ok());
    EXPECT_FALSE(normalize_rel_path("\xED\xA0\x80").ok());  // A surrogate.
    EXPECT_FALSE(normalize_rel_path("\xC0\xAF").ok());      // An overlong "/".
}

/// The length limits count characters for the path and bytes for each name.
TEST(RelPath, Lengths) {
    EXPECT_TRUE(normalize_rel_path(std::string(255, 'a')).ok());
    EXPECT_FALSE(normalize_rel_path(std::string(256, 'a')).ok());
    std::string long_path;
    while (long_path.size() < 400) {
        long_path += "abcdefghi/";
    }
    long_path.resize(400);
    EXPECT_TRUE(normalize_rel_path(long_path).ok());
    EXPECT_FALSE(normalize_rel_path(long_path + "x").ok());
    // 240 two-byte characters are 240 characters, so the path is correct.
    std::string accents;
    for (int i = 0; i < 240; ++i) {
        accents += (i % 100 == 99) ? "/" : "é";
    }
    EXPECT_TRUE(normalize_rel_path(accents).ok());
}

/// is_valid_rel_path() needs the normal form.
TEST(RelPath, Valid) {
    EXPECT_TRUE(dc::assets::is_valid_rel_path("a/b.mp3"));
    EXPECT_FALSE(dc::assets::is_valid_rel_path("a\\b.mp3"));
    EXPECT_FALSE(dc::assets::is_valid_rel_path("a//b.mp3"));
}

/// The names that Windows refuses are reported, one problem for each.
TEST(RelPath, Portable) {
    EXPECT_TRUE(dc::assets::portable_problems("Music/Artist - Title.flac").empty());
    EXPECT_EQ(dc::assets::portable_problems("Music/What?.mp3").size(), 1U);
    EXPECT_EQ(dc::assets::portable_problems("Music/a:b.mp3").size(), 1U);
    EXPECT_EQ(dc::assets::portable_problems("Music /a.mp3").size(), 1U);
    EXPECT_EQ(dc::assets::portable_problems("Music./a.mp3").size(), 1U);
    EXPECT_EQ(dc::assets::portable_problems("con.mp3").size(), 1U);
    EXPECT_EQ(dc::assets::portable_problems("x/LPT1").size(), 1U);
    EXPECT_TRUE(dc::assets::portable_problems("CONSOLE.mp3").empty());
    EXPECT_TRUE(dc::assets::portable_problems("COM0.mp3").empty());
}

/// join_root() puts the relative path below the root.
TEST(RelPath, JoinRoot) {
    const auto joined = dc::assets::join_root("/mnt/media", "Music/a.flac");
    EXPECT_EQ(joined.generic_string(), "/mnt/media/Music/a.flac");
}

/// relative_to_root() gives the part below the root, and not_found for a file outside it.
TEST(RelPath, RelativeToRoot) {
    auto rel = dc::assets::relative_to_root("/mnt/media/", "/mnt/media/./Music/a.flac");
    ASSERT_TRUE(rel.ok()) << rel.error().message;
    EXPECT_EQ(rel.value(), "Music/a.flac");
    auto outside = dc::assets::relative_to_root("/mnt/media", "/mnt/mediaX/a.flac");
    ASSERT_FALSE(outside.ok());
    EXPECT_EQ(outside.error().code, ErrorCode::not_found);
    EXPECT_FALSE(dc::assets::relative_to_root("/mnt/media", "/mnt/media").ok());
}

}  // namespace
