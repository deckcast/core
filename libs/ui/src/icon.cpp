// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/icon.hpp>

#include <algorithm>

namespace dc::ui {

namespace {

/// Maps points on the 16-unit icon grid into a rectangle.
struct Grid16 {
    float x0;
    float y0;
    float k;

    /// Gives the point for grid position (x, y).
    [[nodiscard]] Point operator()(float x, float y) const noexcept { return {x0 + x * k, y0 + y * k}; }
};

}  // namespace

/// Draws an icon centered in a rectangle.
void draw_icon(Painter& painter, Icon icon, const Rect& r, Color color) {
    const float side = std::min(r.width, r.height);
    const float k = side / 16.0f;
    const Grid16 g{r.x + (r.width - side) / 2, r.y + (r.height - side) / 2, k};
    Path p;
    const Stroke line{color, 1.6f * k, LineCap::round};
    switch (icon) {
        case Icon::play:
            p.move_to(g(5, 3)).line_to(g(13, 8)).line_to(g(5, 13)).close();
            painter.fill_path(p, color);
            return;
        case Icon::pause:
            painter.fill_rect({g(4, 3).x, g(4, 3).y, 3 * k, 10 * k}, color, 0.5f * k);
            painter.fill_rect({g(9, 3).x, g(9, 3).y, 3 * k, 10 * k}, color, 0.5f * k);
            return;
        case Icon::cue: p.move_to(g(3, 3)).line_to(g(13, 3)).line_to(g(8, 13)).close(); break;
        case Icon::loop:
            p.add_arc(g(8, 6), 4 * k, 180, 180);
            p.line_to(g(12, 9));
            p.move_to(g(12, 9)).line_to(g(10, 7));
            p.move_to(g(12, 9)).line_to(g(14, 7));
            p.add_arc(g(8, 10), 4 * k, 0, 180);
            p.line_to(g(4, 7));
            break;
        case Icon::open_folder:
            p.move_to(g(2, 4)).line_to(g(6, 4)).line_to(g(7.5f, 5.5f)).line_to(g(14, 5.5f));
            p.line_to(g(14, 13)).line_to(g(2, 13)).close();
            break;
        case Icon::save:
            p.move_to(g(3, 2)).line_to(g(11, 2)).line_to(g(14, 5)).line_to(g(14, 14)).line_to(g(3, 14)).close();
            p.move_to(g(5, 2)).line_to(g(5, 6)).line_to(g(10, 6)).line_to(g(10, 2));
            p.move_to(g(5, 14)).line_to(g(5, 10)).line_to(g(11, 10)).line_to(g(11, 14));
            break;
        case Icon::edit_tags:
            p.move_to(g(2, 8)).line_to(g(7, 3)).line_to(g(13, 3)).line_to(g(13, 9)).line_to(g(8, 14)).close();
            break;
        case Icon::check:
            p.move_to(g(2.7f, 8.7f)).line_to(g(6.7f, 12)).line_to(g(13.3f, 4));
            painter.stroke_path(p, Stroke{color, 2.6f * k, LineCap::round});
            return;
    }
    painter.stroke_path(p, line);
}

/// Gives the English name of an icon.
const char* to_string(Icon icon) noexcept {
    switch (icon) {
        case Icon::play: return "Play";
        case Icon::pause: return "Pause";
        case Icon::cue: return "Cue";
        case Icon::loop: return "Loop";
        case Icon::open_folder: return "Open folder";
        case Icon::save: return "Save";
        case Icon::edit_tags: return "Edit tags";
        case Icon::check: return "Check";
    }
    return "";
}

}  // namespace dc::ui
