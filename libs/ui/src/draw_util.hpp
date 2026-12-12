// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small drawing helpers that several widgets share.

#include <string>
#include <string_view>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/painter.hpp>

namespace dc::ui::detail {

/// The space between the baseline and the underline of composed text.
inline constexpr f32 composition_gap = 2.0f;
/// The thickness of the underline of composed text.
inline constexpr f32 composition_line = 1.5f;

/// Gives the baseline that centers a line of text on the height of a rectangle.
inline f32 baseline_in(const Rect& r, const TextRun& run) noexcept {
    return r.y + (r.height - run.height()) / 2 + run.ascent;
}

/// Shapes a line of text that fits in a width. A text that is too wide is cut at a cluster edge and ends with an
/// ellipsis (U+2026). The result is in the shape cache of the font, like any shaped text.
inline const TextRun& shape_fitted(Font& font, std::string_view text, const TextStyle& style, f32 max_width) {
    const TextRun& full = font.shape(text, style);
    if (full.width <= max_width) {
        return full;
    }
    static constexpr std::string_view ellipsis = "\xE2\x80\xA6";
    const f32 ell = font.shape(ellipsis, style).width;
    // Find the first glyph that does not fit before the ellipsis. Copy the result before the next shape call.
    usize cut = 0;
    const TextRun& again = font.shape(text, style);
    for (const Glyph& g : again.glyphs) {
        if (g.x + g.advance + ell > max_width) {
            cut = g.cluster;
            break;
        }
    }
    while (cut > 0 && text[cut - 1] == ' ') {
        --cut;
    }
    std::string fitted(text.substr(0, cut));
    fitted += ellipsis;
    return font.shape(fitted, style);
}

/// Paints a soft shadow below a popup: rings of black with a small alpha that grow out from the rectangle and move
/// down a little.
inline void paint_shadow(Painter& painter, const Rect& r, f32 radius) {
    for (int i = 6; i >= 1; --i) {
        const f32 s = static_cast<f32>(i) * 2.0f;
        const Rect ring{r.x - s, r.y - s + s / 2, r.width + 2 * s, r.height + 2 * s};
        painter.fill_rect(ring, Color{0, 0, 0, 255}.with_alpha(0.03f), radius + s);
    }
}

}  // namespace dc::ui::detail
