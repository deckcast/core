// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/font.hpp>

#include <deckcast/base/types.hpp>

#include <array>

#include <gtest/gtest.h>

namespace dc::ui {
namespace {

/// Checks that the built-in font loads and has sensible metrics.
TEST(Font, BuiltinLoads) {
    auto font = Font::builtin();
    ASSERT_NE(font, nullptr);
    EXPECT_GT(font->units_per_em(), 0);
    EXPECT_GT(font->ascent(14), 10);
    EXPECT_GT(font->descent(14), 1);
    EXPECT_EQ(Font::builtin(), font);  // Loaded once and shared.
}

/// Checks that bytes that are not a font give an error.
TEST(Font, RejectsData) {
    const std::array<std::byte, 4> junk{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    auto r = Font::load(junk);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::parse);
}

/// Checks the shaping of a word: one glyph per letter, positions that go right, a width that scales with size.
TEST(Font, ShapesText) {
    auto font = Font::builtin();
    const TextRun& run = font->shape("DeckCast", {14});
    ASSERT_EQ(run.glyphs.size(), 8u);
    for (usize i = 1; i < run.glyphs.size(); ++i) {
        EXPECT_GT(run.glyphs[i].x, run.glyphs[i - 1].x);
    }
    EXPECT_GT(run.width, 40);
    const f32 w28 = font->shape("DeckCast", {28}).width;
    EXPECT_NEAR(w28, 2 * run.width, 0.5);
    EXPECT_EQ(font->shape("", {14}).width, 0);
}

/// Checks that the weight and width axes change the text: bold and expanded text are wider.
TEST(Font, VariableAxesChangeWidth) {
    auto font = Font::builtin();
    const f32 regular = font->shape("Start ripping", {14, 400}).width;
    const f32 bold = font->shape("Start ripping", {14, 700}).width;
    const f32 expanded = font->shape("Start ripping", {14, 400, 125}).width;
    const f32 condensed = font->shape("Start ripping", {14, 400, 62}).width;
    EXPECT_GT(bold, regular);
    EXPECT_GT(expanded, regular * 1.1f);
    EXPECT_LT(condensed, regular * 0.9f);
}

/// Checks that bold outlines are heavier than regular outlines: the variation reaches the glyph shapes.
TEST(Font, VariableAxesChangeOutlines) {
    auto font = Font::builtin();
    const u32 glyph = font->shape("l", {14}).glyphs.at(0).id;
    const Rect thin = font->outline(glyph, {14, 100}).bounds();
    const Rect black = font->outline(glyph, {14, 900}).bounds();
    EXPECT_FALSE(thin.empty());
    EXPECT_GT(black.width, thin.width * 1.5f);
}

/// Checks that tabular digits all have the same advance.
TEST(Font, TabularDigits) {
    auto font = Font::builtin();
    const f32 ones = font->shape("1111", {14, 400, 100, true}).width;
    const f32 zeros = font->shape("0000", {14, 400, 100, true}).width;
    EXPECT_NEAR(ones, zeros, 0.01);
}

/// Checks the run cache: the same text and style give the same run; clear_cache empties the cache.
TEST(Font, CachesRuns) {
    auto font = Font::builtin();
    font->clear_cache();
    const TextRun* a = &font->shape("Cue", {14});
    const TextRun* b = &font->shape("Cue", {14});
    EXPECT_EQ(a, b);
    EXPECT_NE(&font->shape("Cue", {15}), a);
    EXPECT_GE(font->cache_size(), 2u);
    font->clear_cache();
    EXPECT_EQ(font->cache_size(), 0u);
}

/// Checks that UTF-8 text with signs outside ASCII shapes, such as the minus sign of "−3.0 dB".
TEST(Font, ShapesUnicode) {
    auto font = Font::builtin();
    const TextRun& run = font->shape(
        "\xE2\x88\x92"
        "3.0 dB",
        {13});
    EXPECT_EQ(run.glyphs.size(), 7u);
    EXPECT_NE(run.glyphs[0].id, 0u);  // Archivo has the minus sign: not the missing glyph.
}

}  // namespace
}  // namespace dc::ui
