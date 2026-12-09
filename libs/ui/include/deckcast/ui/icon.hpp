// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The icon set of the widget boards, drawn as vector paths on a 16 × 16 grid.

#include <deckcast/ui/painter.hpp>

namespace dc::ui {

/// The icons of the widget set.
enum class Icon {
    play,           ///< A filled triangle that points right.
    pause,          ///< Two filled bars.
    cue,            ///< An outlined triangle that points down.
    loop,           ///< A loop with an arrow.
    open_folder,    ///< An outlined folder.
    save,           ///< An outlined floppy disk.
    edit_tags,      ///< An outlined tag.
    check,          ///< A check mark.
    disc,           ///< A disc with a center hole, for a collection or a CD.
    settings,       ///< A gear: a ring with eight spokes.
    chevron_down,   ///< An open arrow that points down, for drop-downs.
    chevron_right,  ///< An open arrow that points right, for submenus.
    chevron_left,   ///< An open arrow that points left, for the previous month.
    calendar,       ///< A calendar page with two rings, for date fields.
    folder,         ///< A closed folder, for folders in a file list.
    file,           ///< A page with a folded corner, for files in a file list.
    arrow_up,       ///< An arrow that points up, for the parent folder.
};

/// Draws an icon centered in a rectangle. The 16-unit grid is scaled to the smaller side of the rectangle.
void draw_icon(Painter& painter, Icon icon, const Rect& r, Color color);

/// Gives the English name of an icon, for screen readers.
[[nodiscard]] const char* to_string(Icon icon) noexcept;

}  // namespace dc::ui
