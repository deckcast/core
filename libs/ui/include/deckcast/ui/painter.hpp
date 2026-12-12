// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The drawing interface that widgets use. All positions are in logical pixels.
/// A Painter collects the drawing of one frame; the surface then renders it.

#include <memory>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/color.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/path.hpp>

namespace dc::ui {

/// How a stroke ends.
enum class LineCap {
    butt,   ///< The stroke stops at the end point.
    round,  ///< The stroke ends with a half circle.
};

/// How to draw the outline of a shape.
struct Stroke {
    Color color;                 ///< Stroke color.
    f32 width{1};                ///< Stroke width.
    LineCap cap{LineCap::butt};  ///< End shape.
    f32 dash{0};                 ///< Length of the dashes and the gaps. 0 gives a solid line.
};

/// How Painter::draw_image draws an image.
struct ImageStyle {
    ImageArea source{};                             ///< The part of the image to draw. The default is all of it.
    ImageSampling sampling{ImageSampling::smooth};  ///< How the image is scaled.
    f32 radius{0};                                  ///< The corner radius of the drawn rectangle.
};

/// The drawing interface for one frame.
class Painter {
public:
    /// Frees the painter.
    virtual ~Painter() = default;

    /// Fills a rectangle. A radius above 0 gives round corners.
    virtual void fill_rect(const Rect& r, Color color, f32 radius = 0) = 0;

    /// Draws the border of a rectangle, inside the rectangle. A radius above 0 gives round corners.
    virtual void stroke_rect(const Rect& r, const Stroke& stroke, f32 radius = 0) = 0;

    /// Fills a circle.
    virtual void fill_circle(Point center, f32 radius, Color color) = 0;

    /// Draws the outline of a circle, centered on the radius.
    virtual void stroke_circle(Point center, f32 radius, const Stroke& stroke) = 0;

    /// Draws an arc. Angles are in degrees: 0 points right, positive angles turn clockwise.
    virtual void stroke_arc(Point center, f32 radius, f32 start_deg, f32 sweep_deg, const Stroke& stroke) = 0;

    /// Draws a straight line.
    virtual void stroke_line(Point a, Point b, const Stroke& stroke) = 0;

    /// Fills a path with the non-zero rule.
    virtual void fill_path(const Path& path, Color color) = 0;

    /// Draws the outline of a path.
    virtual void stroke_path(const Path& path, const Stroke& stroke) = 0;

    /// Draws shaped text. origin is the start of the baseline.
    virtual void draw_text(const TextRun& run, Point origin, Color color) = 0;

    /// Draws an image, scaled to fill the rectangle dest. The painter keeps the scaled pixels between frames, so an
    /// image that does not change is not scaled again on each frame. Do not change the pixels of an image after
    /// it was drawn: make a new image.
    virtual void draw_image(const std::shared_ptr<const Image>& image, const Rect& dest,
                            const ImageStyle& style = {}) = 0;

    /// Limits the drawing to a rectangle, until the matching pop_clip. Clips nest.
    virtual void push_clip(const Rect& r) = 0;

    /// Removes the last clip rectangle.
    virtual void pop_clip() = 0;

    /// Gives the number of draw calls since the start of the frame, for tests and benchmarks.
    [[nodiscard]] virtual usize draw_count() const noexcept = 0;
};

}  // namespace dc::ui
