// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/settings.hpp>

#include <gtest/gtest.h>

#include <filesystem>

namespace {

/// Checks that values set with dotted keys can be read back.
TEST(Settings, SetAndGet) {
    dc::Settings s;
    s.set("audio.buffer_ms", 10);
    s.set("audio.device", "Speakers");
    s.set("ui.dark", true);
    s.set("mixer.gain_db", -3.5);
    EXPECT_EQ(s.get_int("audio.buffer_ms", 0), 10);
    EXPECT_EQ(s.get_string("audio.device", ""), "Speakers");
    EXPECT_TRUE(s.get_bool("ui.dark", false));
    EXPECT_DOUBLE_EQ(s.get_double("mixer.gain_db", 0.0), -3.5);
    EXPECT_DOUBLE_EQ(s.get_double("audio.buffer_ms", 0.0), 10.0);
}

/// Checks that missing keys and wrong types give the fallback.
TEST(Settings, Fallbacks) {
    dc::Settings s;
    s.set("a.b", "text");
    EXPECT_EQ(s.get_int("a.b", 7), 7);
    EXPECT_EQ(s.get_int("a.c", 8), 8);
    EXPECT_FALSE(s.contains("x"));
    EXPECT_FALSE(s.contains(""));
    EXPECT_FALSE(s.contains("a..b"));
}

/// Checks that remove deletes a value and reports a missing one.
TEST(Settings, Remove) {
    dc::Settings s;
    s.set("deck.count", 4);
    EXPECT_TRUE(s.remove("deck.count"));
    EXPECT_FALSE(s.contains("deck.count"));
    EXPECT_FALSE(s.remove("deck.count"));
}

/// Checks that parse accepts a JSON object and refuses other text.
TEST(Settings, Parse) {
    const auto good = dc::Settings::parse(R"({"library": {"path": "/music"}})");
    ASSERT_TRUE(good.ok());
    EXPECT_EQ(good.value().get_string("library.path", ""), "/music");
    EXPECT_FALSE(dc::Settings::parse("not json").ok());
    EXPECT_EQ(dc::Settings::parse("[1, 2]").error().code, dc::ErrorCode::parse);
}

/// Checks that settings saved to a file load back with the same values.
TEST(Settings, SaveAndLoad) {
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / dc::path_from_utf8("dc_settings_test_\xC3\xA9.json");
    dc::Settings s;
    s.set("stream.bitrate", 192);
    ASSERT_TRUE(s.save(file).ok());
    const auto loaded = dc::Settings::load(file);
    ASSERT_TRUE(loaded.ok());
    EXPECT_EQ(loaded.value().get_int("stream.bitrate", 0), 192);
    std::filesystem::remove(file);
}

/// Checks that load reports a missing file.
TEST(Settings, LoadMissingFile) {
    const auto r = dc::Settings::load("/no/such/dir/settings.json");
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, dc::ErrorCode::not_found);
}

}  // namespace
