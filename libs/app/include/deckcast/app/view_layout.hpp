// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The places of the panels in one view. It has no widgets, so tests and tools can use it without a window.

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/settings.hpp>
#include <deckcast/base/types.hpp>

namespace dc::app {

/// The number of layout units in the width and in the height of a view. A panel starts and ends on a unit, so that the
/// edges of the panels line up, and a layout fits each window size.
inline constexpr int kLayoutUnits = 120;

/// The smallest width and height of a panel, in layout units.
inline constexpr int kMinPanelUnits = 12;

/// A direction in a layout.
enum class LayoutAxis { x, y };

/// A rectangle in layout units.
struct PanelRect {
    int x{0};
    int y{0};
    int width{kLayoutUnits};
    int height{kLayoutUnits};

    /// Gives the left or the top edge.
    [[nodiscard]] constexpr int start(LayoutAxis axis) const noexcept { return axis == LayoutAxis::x ? x : y; }
    /// Gives the right or the bottom edge.
    [[nodiscard]] constexpr int end(LayoutAxis axis) const noexcept { return start(axis) + length(axis); }
    /// Gives the width or the height.
    [[nodiscard]] constexpr int length(LayoutAxis axis) const noexcept {
        return axis == LayoutAxis::x ? width : height;
    }
    /// Sets the two edges of a direction.
    constexpr void set(LayoutAxis axis, int from, int to) noexcept {
        (axis == LayoutAxis::x ? x : y) = from;
        (axis == LayoutAxis::x ? width : height) = to - from;
    }
    /// Tells if the ranges of the two rectangles in one direction have a common part.
    [[nodiscard]] constexpr bool meets(const PanelRect& other, LayoutAxis axis) const noexcept {
        return start(axis) < other.end(axis) && other.start(axis) < end(axis);
    }
    /// Tells if the two rectangles have a common part.
    [[nodiscard]] constexpr bool overlaps(const PanelRect& other) const noexcept {
        return meets(other, LayoutAxis::x) && meets(other, LayoutAxis::y);
    }
    /// Tells if a point is in the rectangle.
    [[nodiscard]] constexpr bool contains(int px, int py) const noexcept {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
    /// Tells if the rectangle is in the view and is not too small.
    [[nodiscard]] bool valid() const noexcept;

    /// Compares two rectangles.
    friend constexpr bool operator==(const PanelRect&, const PanelRect&) noexcept = default;
};

/// The place of one panel in a view.
struct PanelPlace {
    std::string panel;  ///< The id of the panel. It has no dot.
    PanelRect rect;     ///< The place. A hidden panel keeps its last place.
    bool shown{true};   ///< Tells if the panel is on the screen.

    /// Compares two places.
    friend bool operator==(const PanelPlace&, const PanelPlace&) = default;
};

/// The layout of one view: its panels and their places. The panels on the screen never overlap, so that a panel cannot
/// hide a control of a different panel.
class ViewLayout {
public:
    /// Makes a layout. id is the fixed name for the settings, with no dot. A panel with a place that is not valid, or
    /// that overlaps an earlier panel, starts hidden.
    ViewLayout(std::string id, std::vector<PanelPlace> places);

    /// Gives the fixed name.
    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    /// Gives the places of the panels on the screen and of the hidden panels.
    [[nodiscard]] std::span<const PanelPlace> places() const noexcept { return places_; }
    /// Gives the place of a panel, or nullptr when the view does not have it.
    [[nodiscard]] const PanelPlace* find(std::string_view panel) const noexcept;
    /// Tells if a panel is on the screen in this view.
    [[nodiscard]] bool shows(std::string_view panel) const noexcept;
    /// Gives the panel on the screen at a point in units, or nullptr.
    [[nodiscard]] const PanelPlace* at(int x, int y) const noexcept;

    /// Moves a panel as a drop does. (x, y) is the new left top corner, and (px, py) is the pointer. On a different
    /// panel, the two panels change places. On free space, the panel goes there, and becomes smaller when the space is
    /// too small. On its own old place, the panel moves as far as it fits. Gives false when nothing changed.
    bool drop(std::string_view panel, int x, int y, int px, int py);

    /// Moves the right or bottom edge (end) or the left or top edge of a panel by a number of units. The panels that
    /// touch the same edge move with it, as with a splitter. Each panel keeps the smallest size. Gives false when
    /// nothing changed.
    bool move_edge(std::string_view panel, LayoutAxis axis, bool end, int delta);

    /// Adds a hidden panel, so that the user can show it later. Does nothing when the view has the panel.
    void add_hidden(std::string panel);
    /// Gives a copy of the layout for a view with a different id.
    [[nodiscard]] ViewLayout with_id(std::string id) const;

    /// Hides a panel. Its space stays free. Gives false when nothing changed.
    bool hide(std::string_view panel);
    /// Shows a panel at its last place. When a different panel is there, it goes in the largest free space, or takes
    /// half of the largest panel. Gives false when the view has no space, or when nothing changed.
    bool show(std::string_view panel);

    /// Writes the places below "views.<id>".
    void save(Settings& to) const;
    /// Reads the places from "views.<id>". It ignores a panel that the view does not have. A panel that is not in the
    /// settings is new in the program, and the function shows it when there is space. Gives false and changes nothing
    /// when the settings do not have the view or when a value is damaged.
    bool load(const Settings& from);

    /// Compares two layouts.
    friend bool operator==(const ViewLayout&, const ViewLayout&) = default;

private:
    /// Gives the place of a panel for a change, or nullptr.
    [[nodiscard]] PanelPlace* edit(std::string_view panel) noexcept;
    /// Tells if no panel on the screen, other than one, is in a rectangle.
    [[nodiscard]] bool is_free(const PanelRect& rect, const PanelPlace* except) const noexcept;
    /// Gives the largest free rectangle that a panel can use, or no value.
    [[nodiscard]] std::optional<PanelRect> largest_free() const;

    std::string id_;
    std::vector<PanelPlace> places_;
};

}  // namespace dc::app
