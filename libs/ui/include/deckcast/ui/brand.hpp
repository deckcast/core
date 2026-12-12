// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DeckCast brand marks, drawn with vectors: the DeckCast symbol, the product marks and the word marks.
///
/// The shapes come from the DeckCast brand canvas. The symbol is a record in the middle of an on-air sign. Each
/// product mark is a record with a label in the product color and three shapes on its right that tell what the
/// product does. The word mark is "DeckCast" in heavy, wide letters, and then the product name in the product color.
///
/// The marks need no image files. They are sharp at all sizes and work with all painters.

#include <optional>
#include <string>
#include <string_view>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/color.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/theme.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

class Painter;

/// The marks of the brand. The order agrees with the brand canvas.
enum class Mark {
    deckcast,  ///< The DeckCast symbol: a record in an on-air sign, in signal orange.
    air,       ///< DeckCast Air: three radio arcs, on-air red.
    floor,     ///< DeckCast Floor: three level bars, stage mint.
    dub,       ///< DeckCast Dub: three flames with yellow cores, ember orange.
    label,     ///< DeckCast Label: three tag lines, tag amber.
    vox,       ///< DeckCast Vox: three rising notes, neon magenta.
    roll,      ///< DeckCast Roll: a film can with a film strip and three frames, bars cyan.
    keep,      ///< DeckCast Keep: a vault door with three shelves, archive violet.
    core,      ///< DeckCast core: the plain record with a cream label.
};

/// Gives the color of a mark: the bright color for dark mode, or the ink color for light mode.
[[nodiscard]] Color mark_color(Mark mark, Mode mode) noexcept;

/// Gives the product name of a mark without "DeckCast", for example "Floor". The DeckCast symbol gives "DeckCast",
/// and core gives "core".
[[nodiscard]] const char* to_string(Mark mark) noexcept;

/// Gives the mark of a theme product.
[[nodiscard]] Mark mark_for(Product product) noexcept;

/// Finds the mark of a program name such as "DeckCast Label" or "deckcast-label". The match ignores case and
/// looks at the last word. Gives no value when no product name is in the text.
[[nodiscard]] std::optional<Mark> mark_for_name(std::string_view name) noexcept;

/// Draws the DeckCast symbol in the middle of a square box. The record is always dark; the on-air arcs and the label
/// use the DeckCast color of the mode.
void draw_symbol(Painter& painter, const Rect& box, Mode mode);

/// Draws a mark in the middle of a square box, without the app icon tile. Mark::deckcast draws the symbol.
void draw_mark(Painter& painter, Mark mark, const Rect& box, Mode mode);

/// Draws the three emission shapes of a mark as a background flourish: scale logical pixels per unit of the 500 by
/// 500 design grid, with the record center at center, at a strength from 0 to 1. The DeckCast symbol and core have
/// no emission and draw nothing.
void draw_flourish(Painter& painter, Mark mark, Point center, f32 scale, Mode mode, f32 strength);

/// Gives the center of the record of a mark that draw_mark draws in a square box.
[[nodiscard]] Point mark_center(Mark mark, const Rect& box);

/// Draws the app icon of a mark: the mark on a dark tile with round corners.
void draw_app_icon(Painter& painter, Mark mark, const Rect& box, Mode mode);

/// A widget that shows one mark in a square.
class BrandMark : public Widget {
public:
    /// Makes the widget for a mark and a side length in logical pixels. Without a mark, the widget shows the mark of
    /// the theme product.
    explicit BrandMark(std::optional<Mark> mark = std::nullopt, f32 side = 72);

    /// Gives the mark, or no value when the widget uses the theme product.
    [[nodiscard]] std::optional<Mark> mark() const noexcept { return mark_; }

    /// Gives Role::image.
    [[nodiscard]] Role role() const noexcept override { return Role::image; }

protected:
    /// Gives the side length in both dimensions.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the mark.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::optional<Mark> mark_;
    f32 side_;
};

/// A widget that shows a word mark: "DeckCast" in the text color and then the product name in the product color,
/// for example "DeckCast Label". A name that does not start with "DeckCast" shows in the text color only.
class WordMark : public Widget {
public:
    /// Makes the word mark for a program name such as "DeckCast Label", at a font size in logical pixels.
    explicit WordMark(std::string name, f32 size = 26);

    /// Gives the full name.
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /// Gives Role::label.
    [[nodiscard]] Role role() const noexcept override { return Role::label; }
    /// Gives the full name.
    [[nodiscard]] std::string accessible_name() const override { return name_; }

protected:
    /// Gives the size of the two words.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the two words.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string name_;
    f32 size_;
};

}  // namespace dc::ui
