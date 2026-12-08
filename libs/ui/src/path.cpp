// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/path.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dc::ui {

namespace {

/// The distance of the control points of a cubic curve that draws a quarter circle of radius 1.
constexpr float kQuarterCircle = 0.5522847498f;

/// Gives the point on a circle at an angle in radians.
Point on_circle(Point c, float r, float rad) noexcept {
    return {c.x + r * std::cos(rad), c.y + r * std::sin(rad)};
}

}  // namespace

/// Starts a new outline at p.
Path& Path::move_to(Point p) {
    verbs_.push_back(PathVerb::move);
    points_.push_back(p);
    current_ = p;
    return *this;
}

/// Adds a straight line from the current point to p.
Path& Path::line_to(Point p) {
    verbs_.push_back(PathVerb::line);
    points_.push_back(p);
    current_ = p;
    return *this;
}

/// Adds a cubic curve from the current point to p, with control points c1 and c2.
Path& Path::cubic_to(Point c1, Point c2, Point p) {
    verbs_.push_back(PathVerb::cubic);
    points_.push_back(c1);
    points_.push_back(c2);
    points_.push_back(p);
    current_ = p;
    return *this;
}

/// Adds a quadratic curve from the current point to p, with control point c. Stored as a cubic curve.
Path& Path::quad_to(Point c, Point p) {
    const Point s = current_;
    const Point c1{s.x + 2.0f / 3.0f * (c.x - s.x), s.y + 2.0f / 3.0f * (c.y - s.y)};
    const Point c2{p.x + 2.0f / 3.0f * (c.x - p.x), p.y + 2.0f / 3.0f * (c.y - p.y)};
    return cubic_to(c1, c2, p);
}

/// Closes the current outline.
Path& Path::close() {
    verbs_.push_back(PathVerb::close);
    return *this;
}

/// Adds a closed rectangle with round corners. A radius of 0 gives square corners.
Path& Path::add_rect(const Rect& r, float radius) {
    const float rad = std::clamp(radius, 0.0f, std::min(r.width, r.height) / 2);
    if (rad <= 0) {
        move_to({r.x, r.y});
        line_to({r.right(), r.y});
        line_to({r.right(), r.bottom()});
        line_to({r.x, r.bottom()});
        return close();
    }
    const float k = rad * (1 - kQuarterCircle);
    move_to({r.x + rad, r.y});
    line_to({r.right() - rad, r.y});
    cubic_to({r.right() - k, r.y}, {r.right(), r.y + k}, {r.right(), r.y + rad});
    line_to({r.right(), r.bottom() - rad});
    cubic_to({r.right(), r.bottom() - k}, {r.right() - k, r.bottom()}, {r.right() - rad, r.bottom()});
    line_to({r.x + rad, r.bottom()});
    cubic_to({r.x + k, r.bottom()}, {r.x, r.bottom() - k}, {r.x, r.bottom() - rad});
    line_to({r.x, r.y + rad});
    cubic_to({r.x, r.y + k}, {r.x + k, r.y}, {r.x + rad, r.y});
    return close();
}

/// Adds a closed circle.
Path& Path::add_circle(Point center, float radius) {
    add_arc(center, radius, 0, 360);
    return close();
}

/// Adds an open arc. Angles are in degrees, 0 points right and positive angles turn clockwise on screen.
Path& Path::add_arc(Point center, float radius, float start_deg, float sweep_deg) {
    constexpr float kDeg = std::numbers::pi_v<float> / 180.0f;
    const float sweep = std::clamp(sweep_deg, -360.0f, 360.0f);
    const int segments = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / 90.0f - 1e-4f)));
    const float step = sweep / static_cast<float>(segments) * kDeg;
    // The control distance for an arc of angle a is 4/3 * tan(a/4).
    const float k = 4.0f / 3.0f * std::tan(step / 4.0f) * radius;
    float a = start_deg * kDeg;
    move_to(on_circle(center, radius, a));
    for (int i = 0; i < segments; ++i) {
        const float b = a + step;
        const Point p0 = on_circle(center, radius, a);
        const Point p1 = on_circle(center, radius, b);
        const Point c1{p0.x - k * std::sin(a), p0.y + k * std::cos(a)};
        const Point c2{p1.x + k * std::sin(b), p1.y - k * std::cos(b)};
        cubic_to(c1, c2, p1);
        a = b;
    }
    return *this;
}

/// Removes all steps.
void Path::clear() noexcept {
    verbs_.clear();
    points_.clear();
    current_ = {};
}

/// Gives the smallest rectangle that holds all points, control points included.
Rect Path::bounds() const noexcept {
    if (points_.empty()) {
        return {};
    }
    float l = points_[0].x, t = points_[0].y, r = l, b = t;
    for (const Point& p : points_) {
        l = std::min(l, p.x);
        t = std::min(t, p.y);
        r = std::max(r, p.x);
        b = std::max(b, p.y);
    }
    return {l, t, r - l, b - t};
}

}  // namespace dc::ui
