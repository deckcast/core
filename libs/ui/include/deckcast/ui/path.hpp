// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A vector path of lines and cubic Bézier curves.

#include <cstdint>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/geometry.hpp>

namespace dc::ui {

/// One step of a path.
enum class PathVerb : u8 {
    move,   ///< Starts a new outline at one point.
    line,   ///< Adds a straight line to one point.
    cubic,  ///< Adds a cubic curve: two control points and the end point.
    close,  ///< Closes the outline. Uses no points.
};

/// A vector path. Points are in the coordinates of the caller.
class Path {
public:
    /// Starts a new outline at p.
    Path& move_to(Point p);
    /// Adds a straight line from the current point to p.
    Path& line_to(Point p);
    /// Adds a cubic curve from the current point to p, with control points c1 and c2.
    Path& cubic_to(Point c1, Point c2, Point p);
    /// Adds a quadratic curve from the current point to p, with control point c. Stored as a cubic curve.
    Path& quad_to(Point c, Point p);
    /// Closes the current outline.
    Path& close();

    /// Adds a closed rectangle with round corners. A radius of 0 gives square corners.
    Path& add_rect(const Rect& r, f32 radius = 0);
    /// Adds a closed circle.
    Path& add_circle(Point center, f32 radius);
    /// Adds an open arc. Angles are in degrees, 0 points right and positive angles turn clockwise on screen.
    Path& add_arc(Point center, f32 radius, f32 start_deg, f32 sweep_deg);

    /// Removes all steps.
    void clear() noexcept;
    /// Tells if the path has no steps.
    [[nodiscard]] bool empty() const noexcept { return verbs_.empty(); }
    /// Gives the steps.
    [[nodiscard]] const std::vector<PathVerb>& verbs() const noexcept { return verbs_; }
    /// Gives the points of all steps, in order.
    [[nodiscard]] const std::vector<Point>& points() const noexcept { return points_; }
    /// Gives the smallest rectangle that holds all points, control points included.
    [[nodiscard]] Rect bounds() const noexcept;

private:
    std::vector<PathVerb> verbs_;
    std::vector<Point> points_;
    Point current_{};
};

}  // namespace dc::ui
