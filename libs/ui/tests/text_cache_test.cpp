// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the text bitmap cache of the CPU renderer. The golden-image tests check that cached text looks the same as
// text from outlines.

#include <cstdint>
#include <string>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/font.hpp>

#include "thorvg_painter.hpp"

namespace dc::ui {
namespace {

using detail::TextCache;

/// Checks that the same run in the same color and position gives the same bitmap, and draws it once.
TEST(TextCache, ReusesBitmaps) {
    TextCache cache;
    auto font = Font::builtin();
    const TextRun& run = font->shape("Start ripping", {14});
    cache.begin_frame();
    const TextCache::Bitmap* a = cache.get(run, Color::hex(0xFFFFFF), 1, 0, 0);
    const TextCache::Bitmap* b = cache.get(run, Color::hex(0xFFFFFF), 1, 0, 0);
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(a, b);
    EXPECT_EQ(cache.size(), 1u);
    EXPECT_GT(a->width, static_cast<int>(run.width));
    EXPECT_GE(a->height, static_cast<int>(run.ascent));
}

/// Checks that a new color, scale or subpixel position gives a new bitmap.
TEST(TextCache, KeysOnColorScaleAndPosition) {
    TextCache cache;
    auto font = Font::builtin();
    const TextRun& run = font->shape("Cue", {14});
    cache.begin_frame();
    (void)cache.get(run, Color::hex(0xFFFFFF), 1, 0, 0);
    (void)cache.get(run, Color::hex(0x2EE6A6), 1, 0, 0);
    const TextCache::Bitmap* big = cache.get(run, Color::hex(0xFFFFFF), 2, 0, 0);
    (void)cache.get(run, Color::hex(0xFFFFFF), 1, 2, 0);
    EXPECT_EQ(cache.size(), 4u);
    const TextCache::Bitmap* small = cache.get(run, Color::hex(0xFFFFFF), 1, 0, 0);
    ASSERT_NE(big, nullptr);
    ASSERT_NE(small, nullptr);
    EXPECT_GT(big->width, small->width * 3 / 2);
}

/// Checks that a new color of a run uses the glyph masks of the first color, so ThorVG fills no outline again.
TEST(TextCache, SharesGlyphMasks) {
    TextCache cache;
    auto font = Font::builtin();
    const TextRun& run = font->shape("Quantize", {14});
    cache.begin_frame();
    (void)cache.get(run, Color::hex(0xFFFFFF), 1, 0, 0);
    const usize glyphs = cache.glyph_count();
    EXPECT_GT(glyphs, 0u);
    EXPECT_LE(glyphs, run.glyphs.size());
    (void)cache.get(run, Color::hex(0xFF3D5A), 1, 0, 0);
    EXPECT_EQ(cache.glyph_count(), glyphs);
    EXPECT_EQ(cache.size(), 2u);
}

/// Checks that the bitmap holds the glyph pixels: some pixels are opaque and the corners are clear.
TEST(TextCache, DrawsTheGlyphs) {
    TextCache cache;
    auto font = Font::builtin();
    const TextRun& run = font->shape("H", {40, 700});
    cache.begin_frame();
    const TextCache::Bitmap* b = cache.get(run, Color::hex(0xFFFFFF), 1, 0, 0);
    ASSERT_NE(b, nullptr);
    int opaque = 0;
    for (u32 p : b->pixels) {
        opaque += (p >> 24) == 0xFF ? 1 : 0;
    }
    EXPECT_GT(opaque, 100);
    EXPECT_EQ(b->pixels.front(), 0u);
    EXPECT_EQ(b->pixels.back(), 0u);
}

/// Checks that a cache over its size limit removes the bitmaps that recent frames did not use, and keeps the others.
TEST(TextCache, RemovesOldBitmapsWhenFull) {
    TextCache cache;
    auto font = Font::builtin();
    cache.begin_frame();
    // Each run takes about 0.65 MB at scale 3, so 26 runs pass the limit of 16 MB.
    for (int i = 0; i < 26; ++i) {
        const TextRun& run = font->shape(std::string(60, static_cast<char>('A' + i)), {24, 700});
        ASSERT_NE(cache.get(run, Color::hex(0xFFFFFF), 3, 0, 0), nullptr);
    }
    ASSERT_GT(cache.bytes(), TextCache::max_bytes);
    const TextRun& keep = font->shape("Keep", {14});
    for (int frame = 0; frame < 3; ++frame) {
        cache.begin_frame();
        (void)cache.get(keep, Color::hex(0xFFFFFF), 1, 0, 0);
    }
    EXPECT_EQ(cache.size(), 1u);
}

}  // namespace
}  // namespace dc::ui
