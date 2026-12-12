// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/theme_file.hpp>

#include <deckcast/base/types.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace dc::ui {
namespace {

/// A new empty folder for one test, removed at the end of the test.
class TempFolder {
public:
    /// Makes the folder in the temporary folder of the system.
    TempFolder() {
        std::random_device rd;
        path_ = std::filesystem::temp_directory_path() / ("dc-theme-test-" + std::to_string(rd()));
        std::filesystem::create_directories(path_);
    }

    /// Removes the folder and all its files.
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    /// Gives the path of the folder.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Writes a text file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

/// Checks the three color forms and the text that is not a color.
TEST(ThemeFile, ParseColor) {
    EXPECT_EQ(parse_color("#3A7"), (Color{0x33, 0xAA, 0x77, 255}));
    EXPECT_EQ(parse_color("#33aa77"), (Color{0x33, 0xAA, 0x77, 255}));
    EXPECT_EQ(parse_color(" #33AA77CC "), (Color{0x33, 0xAA, 0x77, 0xCC}));
    EXPECT_FALSE(parse_color(""));
    EXPECT_FALSE(parse_color("33AA77"));
    EXPECT_FALSE(parse_color("#33AA7"));
    EXPECT_FALSE(parse_color("#33AA7G"));
    EXPECT_FALSE(parse_color("red"));
}

/// Checks that format_color writes alpha only when the color is not opaque, and that parse_color reads it back.
TEST(ThemeFile, FormatColor) {
    EXPECT_EQ(format_color(Color::hex(0x2EE6A6)), "#2EE6A6");
    EXPECT_EQ(format_color(Color{1, 2, 3, 4}), "#01020304");
    for (const Color c : {Color::hex(0x000000), Color::hex(0xFFFFFF), Color{0x12, 0x34, 0x56, 0x78}}) {
        EXPECT_EQ(parse_color(format_color(c)), c);
    }
}

/// Checks the names of the tokens in both directions.
TEST(ThemeFile, TokenNames) {
    for (usize i = 0; i < color_token_count; ++i) {
        const auto token = static_cast<ColorToken>(i);
        EXPECT_EQ(color_token(to_string(token)), token);
    }
    EXPECT_STREQ(to_string(ColorToken::text_muted), "text_muted");
    EXPECT_FALSE(color_token("textmuted"));
}

/// Checks the sections, the comments and the order of the layers of one file.
TEST(ThemeFile, ParseSections) {
    const ColorOverrides c = parse_theme_colors(
        "\xEF\xBB\xBF# comment\r\n"
        "; comment\n"
        "accent = #FF0000\n"
        "\n"
        "[dark]\n"
        "  page=#101010  \n"
        "[light]\n"
        "page = #F0F0F0\n"
        "accent = #0000FF\n"
        "[all]\n"
        "text = #808080");
    EXPECT_EQ(c.get(ColorToken::accent, Mode::dark), Color::hex(0xFF0000));
    EXPECT_EQ(c.get(ColorToken::accent, Mode::light), Color::hex(0x0000FF));
    EXPECT_EQ(c.get(ColorToken::page, Mode::dark), Color::hex(0x101010));
    EXPECT_EQ(c.get(ColorToken::page, Mode::light), Color::hex(0xF0F0F0));
    EXPECT_EQ(c.stored(ColorToken::text, std::nullopt), Color::hex(0x808080));
    EXPECT_FALSE(c.get(ColorToken::surface, Mode::dark));
}

/// Checks that bad lines are ignored, reported with their line numbers, and do not stop the reader.
TEST(ThemeFile, ParseProblems) {
    std::vector<ThemeFileProblem> problems;
    const ColorOverrides c = parse_theme_colors(
        "accent\n"
        "colour = #FFFFFF\n"
        "text = white\n"
        "[night]\n"
        "page = #123456\n",
        &problems, "a.ini");
    ASSERT_EQ(problems.size(), 4U);
    EXPECT_EQ(problems[0].line, 1);
    EXPECT_EQ(problems[1].line, 2);
    EXPECT_EQ(problems[2].line, 3);
    EXPECT_EQ(problems[3].line, 4);
    EXPECT_EQ(problems[0].file, "a.ini");
    EXPECT_NE(problems[1].message.find("colour"), std::string::npos);
    // After an unknown section the lines are for both modes.
    EXPECT_EQ(c.stored(ColorToken::page, std::nullopt), Color::hex(0x123456));
    EXPECT_FALSE(c.get(ColorToken::text, Mode::dark));
}

/// Checks that format_theme_colors writes text that parse_theme_colors reads back to the same colors.
TEST(ThemeFile, FormatRoundTrip) {
    ColorOverrides c;
    c.set(ColorToken::accent, Color::hex(0x8844FF));
    c.set(ColorToken::page, Color::hex(0x050505), Mode::dark);
    c.set(ColorToken::page, Color::hex(0xFAFAFA), Mode::light);
    c.set(ColorToken::focus, Color{1, 2, 3, 128}, Mode::light);
    const std::string text = format_theme_colors(c);
    EXPECT_NE(text.find("accent = #8844FF"), std::string::npos);
    EXPECT_NE(text.find("[dark]\npage = #050505"), std::string::npos);
    std::vector<ThemeFileProblem> problems;
    EXPECT_EQ(parse_theme_colors(text, &problems), c);
    EXPECT_TRUE(problems.empty());
    EXPECT_TRUE(parse_theme_colors(format_theme_colors({})).empty());
}

/// Checks the file round trip, the folder that write makes, and the error for a missing file.
TEST(ThemeFile, WriteAndRead) {
    const TempFolder folder;
    const auto file = folder.path() / "sub" / "theme.ini";
    ColorOverrides c;
    c.set(ColorToken::text, Color::hex(0xEEEEEE), Mode::dark);
    ASSERT_TRUE(write_theme_colors(c, file).ok());
    EXPECT_FALSE(std::filesystem::exists(folder.path() / "sub" / "theme.ini.tmp"));
    auto read = read_theme_colors(file);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value(), c);
    auto missing = read_theme_colors(folder.path() / "none.ini");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
}

/// Checks that a color of an upper layer wins, and that a color for both modes also wins over the colors for one
/// mode below it.
TEST(ColorOverrides, MergeLayers) {
    ColorOverrides low;
    low.set(ColorToken::accent, Color::hex(0x111111));
    low.set(ColorToken::page, Color::hex(0x222222), Mode::dark);
    low.set(ColorToken::text, Color::hex(0x333333), Mode::light);
    ColorOverrides high;
    high.set(ColorToken::page, Color::hex(0x444444));
    high.set(ColorToken::accent, Color::hex(0x555555), Mode::light);
    low.merge(high);
    EXPECT_EQ(low.get(ColorToken::page, Mode::dark), Color::hex(0x444444));
    EXPECT_EQ(low.get(ColorToken::accent, Mode::dark), Color::hex(0x111111));
    EXPECT_EQ(low.get(ColorToken::accent, Mode::light), Color::hex(0x555555));
    EXPECT_EQ(low.get(ColorToken::text, Mode::light), Color::hex(0x333333));
    EXPECT_FALSE(low.get(ColorToken::text, Mode::dark));
    low.clear(ColorToken::accent, Mode::light);
    EXPECT_EQ(low.get(ColorToken::accent, Mode::light), Color::hex(0x111111));
}

/// Checks the WCAG contrast ratio at its two ends.
TEST(ColorOverrides, ContrastRatio) {
    EXPECT_NEAR(contrast_ratio(Color::hex(0x000000), Color::hex(0xFFFFFF)), 21.0, 1e-9);
    EXPECT_NEAR(contrast_ratio(Color::hex(0x777777), Color::hex(0x777777)), 1.0, 1e-9);
    EXPECT_NEAR(contrast_ratio(Color::hex(0x777777), Color::hex(0xFFFFFF)), 4.48, 0.01);
}

/// Checks that the focus follows a new accent, and that on_accent becomes black or white for contrast.
TEST(ColorOverrides, ApplyFollowsTheAccent) {
    ColorOverrides c;
    c.set(ColorToken::accent, Color::hex(0x1A237E));  // A dark blue: white text.
    Theme t = Theme::make(Product::floor, Mode::dark, c);
    EXPECT_EQ(t.colors.accent, Color::hex(0x1A237E));
    EXPECT_EQ(t.colors.focus, Color::hex(0x1A237E));
    EXPECT_EQ(t.colors.on_accent, Color::hex(0xFFFFFF));

    c.set(ColorToken::accent, Color::hex(0xFFEB3B));  // A light yellow: dark text.
    c.set(ColorToken::focus, Color::hex(0xFF00FF));
    t = Theme::make(Product::floor, Mode::dark, c);
    EXPECT_EQ(t.colors.on_accent, Color::hex(0x0E0F13));
    EXPECT_EQ(t.colors.focus, Color::hex(0xFF00FF));

    c.set(ColorToken::on_accent, Color::hex(0x00FF00));
    EXPECT_EQ(Theme::make(Product::floor, Mode::dark, c).colors.on_accent, Color::hex(0x00FF00));
}

/// Checks that empty overrides give the built-in theme, and that a color for one mode does not change the other.
TEST(ColorOverrides, ApplyPerMode) {
    const Theme plain = Theme::make(Product::label, Mode::light);
    EXPECT_EQ(Theme::make(Product::label, Mode::light, {}).colors.page, plain.colors.page);
    ColorOverrides c;
    c.set(ColorToken::page, Color::hex(0x000000), Mode::dark);
    EXPECT_EQ(Theme::make(Product::label, Mode::light, c).colors.page, plain.colors.page);
    EXPECT_EQ(Theme::make(Product::label, Mode::dark, c).colors.page, Color::hex(0x000000));
    // A palette color that is not changed keeps the built-in value, the focus too.
    EXPECT_EQ(Theme::make(Product::label, Mode::dark, c).colors.focus,
              Theme::make(Product::label, Mode::dark).colors.focus);
}

/// Checks the order of the layers: app colors, then each file. A missing file is not a problem; a bad line is.
TEST(ThemeFile, LoadLayers) {
    const TempFolder folder;
    const auto system = folder.path() / "system.ini";
    const auto user = folder.path() / "user.ini";
    const auto app = folder.path() / "app.ini";
    write_text(system, "accent = #111111\npage = #222222\ntext = #333333\n");
    write_text(app, "accent = #444444\nbad line\n");
    ColorOverrides code;
    code.set(ColorToken::accent, Color::hex(0x999999));
    code.set(ColorToken::surface, Color::hex(0x888888));
    const ThemeColors out = load_theme_colors({system, user, {}, app}, code);
    EXPECT_EQ(out.colors.get(ColorToken::accent, Mode::dark), Color::hex(0x444444));
    EXPECT_EQ(out.colors.get(ColorToken::page, Mode::dark), Color::hex(0x222222));
    EXPECT_EQ(out.colors.get(ColorToken::surface, Mode::dark), Color::hex(0x888888));
    ASSERT_EQ(out.problems.size(), 1U);
    EXPECT_EQ(out.problems[0].file, app);
    EXPECT_EQ(out.problems[0].line, 2);
}

/// Checks the file names of a product.
TEST(ThemeFile, FileNames) {
    const ThemeFiles f = theme_files(Product::label);
    if (!f.user.empty()) {
        EXPECT_EQ(f.user.filename(), "theme.ini");
        EXPECT_EQ(f.user_app.filename(), "theme-label.ini");
        EXPECT_EQ(f.user.parent_path(), f.user_app.parent_path());
    }
    if (!f.system.empty()) {
        EXPECT_EQ(f.system.filename(), "theme.ini");
        EXPECT_NE(f.system, f.user);
    }
}

}  // namespace
}  // namespace dc::ui
