// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The cards of the Widget set boards, built from dc_ui widgets.
/// The golden-image tests, the benchmarks and the gallery example use them.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/surface.hpp>

namespace dc::ui::gallery {

/// One card of the gallery.
struct Entry {
    std::string name;                               ///< File name part, for example "buttons".
    std::function<std::unique_ptr<Widget>()> make;  ///< Makes the card.
    f32 width{340};                                 ///< Width of the card in logical pixels.
    std::function<void(Root&)> open{};              ///< Opens the popups of the card after the layout, or empty.
};

/// Makes a cover-like image: a diagonal color ramp, a ring and a bar. The same size always gives the same pixels.
[[nodiscard]] Image make_cover(int width, int height);

/// Gives all cards, in the order of the boards.
[[nodiscard]] std::vector<Entry> entries();

/// Gives a short name for a theme, for example "floor-dark".
[[nodiscard]] std::string theme_name(const Theme& theme);

/// Puts a card on a page with a margin of 16 pixels, does the layout, runs one tick and renders it.
[[nodiscard]] Image render(const Entry& entry, const Theme& theme, f32 scale = 1);

}  // namespace dc::ui::gallery
