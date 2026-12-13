// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The logo of AcoustID, the song identification service, drawn with vectors. Programs show it on the
/// page that connects the AcoustID account of the DJ, and next to song names that come from AcoustID.
///
/// The shapes come from the logo file of the AcoustID server (misc/logo.svg, MIT licence, copyright
/// Lukas Lalinsky). AcoustID is the name of the service of AcoustID OÜ; the logo shows where the data
/// comes from, and does not mean that AcoustID endorses DeckCast.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/color.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/theme.hpp>
#include <deckcast/ui/widget.hpp>

#include <string_view>

namespace dc::ui {

class Painter;

/// The width of the logo divided by its height.
inline constexpr f32 acoustid_logo_aspect = 100.67853F / 20.842449F;

/// The red of "id" in the logo.
inline constexpr u32 acoustid_red = 0xAA0000;

/// The address that the logo links to.
inline constexpr std::string_view acoustid_logo_link = "https://acoustid.org";

/// Gives the color of the letters "Acoust": black in light mode, as in the original, and cream in
/// dark mode, so that the logo can be read on dark backgrounds. "id" stays red.
[[nodiscard]] Color acoustid_text_color(Mode mode) noexcept;

/// Draws the logo as large as it fits in the box, in the middle, with its own aspect ratio.
void draw_acoustid_logo(Painter& painter, const Rect& box, Mode mode);

/// A widget that shows the AcoustID logo at a height in logical pixels. Its accessible name is
/// "AcoustID logo". A program that opens acoustid_logo_link on a click puts it in a button or a link.
class AcoustIdLogo : public Widget {
public:
    /// Makes the widget for a height in logical pixels.
    explicit AcoustIdLogo(f32 height = 24);

    /// Gives Role::image.
    [[nodiscard]] Role role() const noexcept override { return Role::image; }

protected:
    /// Gives the height and the width of the aspect ratio.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the logo.
    void paint(Painter& painter, Context& ctx) const override;

private:
    f32 height_;
};

}  // namespace dc::ui
