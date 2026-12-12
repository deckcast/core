// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Points, sizes, rectangles and insets in logical pixels.
/// A logical pixel is one physical pixel at 100% scale and two physical pixels at 200% scale.

#include <deckcast/base/types.hpp>

#include <algorithm>

namespace dc::ui {

/// A position in logical pixels. The x axis goes right and the y axis goes down.
struct Point {
    f32 x{0};  ///< Horizontal position.
    f32 y{0};  ///< Vertical position.

    /// Adds two points.
    friend constexpr Point operator+(Point a, Point b) noexcept { return {a.x + b.x, a.y + b.y}; }
    /// Subtracts one point from another.
    friend constexpr Point operator-(Point a, Point b) noexcept { return {a.x - b.x, a.y - b.y}; }
    /// Compares two points.
    friend constexpr bool operator==(Point a, Point b) noexcept = default;
};

/// A width and a height in logical pixels.
struct Size {
    f32 width{0};   ///< Width.
    f32 height{0};  ///< Height.

    /// Compares two sizes.
    friend constexpr bool operator==(Size a, Size b) noexcept = default;
};

/// Space on each side of a rectangle.
struct Insets {
    f32 left{0};    ///< Space on the left side.
    f32 top{0};     ///< Space on the top side.
    f32 right{0};   ///< Space on the right side.
    f32 bottom{0};  ///< Space on the bottom side.

    /// Makes insets with the same value on all sides.
    static constexpr Insets all(f32 v) noexcept { return {v, v, v, v}; }
    /// Makes insets with one value for left and right and one value for top and bottom.
    static constexpr Insets symmetric(f32 horizontal, f32 vertical) noexcept {
        return {horizontal, vertical, horizontal, vertical};
    }
    /// Gives the sum of the left and right insets.
    [[nodiscard]] constexpr f32 horizontal() const noexcept { return left + right; }
    /// Gives the sum of the top and bottom insets.
    [[nodiscard]] constexpr f32 vertical() const noexcept { return top + bottom; }
};

/// A rectangle with its top-left corner at (x, y).
struct Rect {
    f32 x{0};       ///< Left edge.
    f32 y{0};       ///< Top edge.
    f32 width{0};   ///< Width. Not negative.
    f32 height{0};  ///< Height. Not negative.

    /// Makes a rectangle from a position and a size.
    static constexpr Rect from(Point origin, Size size) noexcept {
        return {origin.x, origin.y, size.width, size.height};
    }

    /// Gives the right edge.
    [[nodiscard]] constexpr f32 right() const noexcept { return x + width; }
    /// Gives the bottom edge.
    [[nodiscard]] constexpr f32 bottom() const noexcept { return y + height; }
    /// Gives the top-left corner.
    [[nodiscard]] constexpr Point origin() const noexcept { return {x, y}; }
    /// Gives the size.
    [[nodiscard]] constexpr Size size() const noexcept { return {width, height}; }
    /// Gives the center point.
    [[nodiscard]] constexpr Point center() const noexcept { return {x + width / 2, y + height / 2}; }
    /// Tells if the rectangle has no area.
    [[nodiscard]] constexpr bool empty() const noexcept { return width <= 0 || height <= 0; }

    /// Tells if a point is inside the rectangle. The left and top edges are inside; the right and bottom edges are not.
    [[nodiscard]] constexpr bool contains(Point p) const noexcept {
        return p.x >= x && p.y >= y && p.x < x + width && p.y < y + height;
    }

    /// Gives the rectangle made smaller by the insets. The size does not go below zero.
    [[nodiscard]] constexpr Rect inset(Insets in) const noexcept {
        return {x + in.left, y + in.top, std::max(0.0f, width - in.horizontal()),
                std::max(0.0f, height - in.vertical())};
    }

    /// Gives the rectangle made smaller by the same amount on each side.
    [[nodiscard]] constexpr Rect inset(f32 v) const noexcept { return inset(Insets::all(v)); }

    /// Gives the part that this rectangle and another rectangle have in common.
    [[nodiscard]] constexpr Rect intersect(const Rect& o) const noexcept {
        const f32 l = std::max(x, o.x);
        const f32 t = std::max(y, o.y);
        const f32 r = std::min(right(), o.right());
        const f32 b = std::min(bottom(), o.bottom());
        return {l, t, std::max(0.0f, r - l), std::max(0.0f, b - t)};
    }

    /// Compares two rectangles.
    friend constexpr bool operator==(const Rect& a, const Rect& b) noexcept = default;
};

}  // namespace dc::ui
