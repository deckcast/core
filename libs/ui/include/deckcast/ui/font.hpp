// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Fonts and shaped text. FreeType reads the font file and gives glyph outlines.
/// HarfBuzz shapes the text: it picks the glyphs and their positions.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/path.hpp>

namespace dc::ui {

class Font;

/// How to draw a piece of text.
struct TextStyle {
    f32 size{14};         ///< Font size in logical pixels (the em size).
    f32 weight{400};      ///< Weight, from 100 (thin) to 900 (black). 400 is regular and 700 is bold.
    f32 width{100};       ///< Width in percent, from 62 (condensed) to 125 (expanded). 100 is normal.
    bool tabular{false};  ///< Use digits of equal width, for times, BPM and other numbers that change.

    /// Compares two styles.
    friend bool operator==(const TextStyle& a, const TextStyle& b) noexcept = default;
};

/// One glyph of shaped text.
struct Glyph {
    u32 id{0};       ///< The glyph index in the font.
    f32 x{0};        ///< Horizontal position of the glyph origin from the start of the run, in logical pixels.
    f32 y{0};        ///< Vertical offset from the baseline, in logical pixels. Positive is down.
    u32 cluster{0};  ///< The byte offset in the UTF-8 text of the first character that the glyph shows.
    f32 advance{0};  ///< The horizontal advance of the glyph, in logical pixels.
};

/// A line of shaped text: glyphs and their positions, for one font and one style.
struct TextRun {
    const Font* font{nullptr};  ///< The font that shaped the text. It must live longer than the run.
    TextStyle style;            ///< The style of the text.
    std::vector<Glyph> glyphs;  ///< The glyphs in visual order.
    f32 width{0};               ///< The advance width of the whole run, in logical pixels.
    f32 ascent{0};              ///< Distance from the baseline to the top of the line, in logical pixels.
    f32 descent{0};             ///< Distance from the baseline to the bottom of the line, in logical pixels.

    /// Gives the line height: ascent plus descent.
    [[nodiscard]] f32 height() const noexcept { return ascent + descent; }
};

/// A font file, ready to shape text and give glyph outlines.
/// A Font is not thread-safe: use it from the UI thread only.
class Font {
public:
    /// Loads a font from the bytes of a TrueType or OpenType file. The font keeps a copy of the bytes.
    static Result<std::shared_ptr<Font>> load(std::span<const std::byte> data);

    /// Gives the font that comes with dc_ui: Archivo (SIL Open Font License), with its weight and width axes.
    /// The font is loaded once and then shared.
    static std::shared_ptr<Font> builtin();

    /// Frees the font.
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    /// Shapes one line of UTF-8 text. The result is cached, so a second call with the same text and style is fast.
    [[nodiscard]] const TextRun& shape(std::string_view utf8, const TextStyle& style);

    /// Gives the outline of a glyph in font units. The y axis goes up. The result is cached.
    [[nodiscard]] const Path& outline(u32 glyph, const TextStyle& style);

    /// Gives the number of font units in one em.
    [[nodiscard]] f32 units_per_em() const noexcept;

    /// Gives the distance from the baseline to the top of a line, in logical pixels, for a font size.
    [[nodiscard]] f32 ascent(f32 size) const noexcept;

    /// Gives the distance from the baseline to the bottom of a line, in logical pixels, for a font size.
    [[nodiscard]] f32 descent(f32 size) const noexcept;

    /// Gives the number of shaped runs and glyph outlines in the caches, for tests and benchmarks.
    [[nodiscard]] usize cache_size() const noexcept;

    /// Removes all shaped runs and glyph outlines from the caches.
    void clear_cache() noexcept;

private:
    struct Impl;
    /// Makes a font from its loaded state.
    explicit Font(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::ui
