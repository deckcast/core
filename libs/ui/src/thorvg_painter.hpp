// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Painter that builds a ThorVG scene. The software surface uses it now; the GPU surfaces will use it too.

#include <vector>

#include <thorvg.h>

#include <deckcast/ui/painter.hpp>

namespace dc::ui::detail {

/// Keeps ThorVG started while at least one object of this type exists.
class ThorvgEngine {
public:
    /// Starts ThorVG the first time.
    ThorvgEngine();
    /// Stops ThorVG after the last object is freed.
    ~ThorvgEngine();
    ThorvgEngine(const ThorvgEngine&) = delete;
    ThorvgEngine& operator=(const ThorvgEngine&) = delete;
};

/// A Painter that adds ThorVG shapes to a scene.
class ThorvgPainter final : public Painter {
public:
    /// Starts a new frame. The scale goes from logical to physical pixels.
    void begin(float scale);
    /// Gives the scene of the frame to the caller, who then owns it.
    [[nodiscard]] tvg::Scene* finish();

    /// Fills a rectangle.
    void fill_rect(const Rect& r, Color color, float radius) override;
    /// Draws the border of a rectangle, inside the rectangle.
    void stroke_rect(const Rect& r, const Stroke& stroke, float radius) override;
    /// Fills a circle.
    void fill_circle(Point center, float radius, Color color) override;
    /// Draws the outline of a circle.
    void stroke_circle(Point center, float radius, const Stroke& stroke) override;
    /// Draws an arc.
    void stroke_arc(Point center, float radius, float start_deg, float sweep_deg, const Stroke& stroke) override;
    /// Draws a straight line.
    void stroke_line(Point a, Point b, const Stroke& stroke) override;
    /// Fills a path.
    void fill_path(const Path& path, Color color) override;
    /// Draws the outline of a path.
    void stroke_path(const Path& path, const Stroke& stroke) override;
    /// Draws shaped text.
    void draw_text(const TextRun& run, Point origin, Color color) override;
    /// Limits the drawing to a rectangle.
    void push_clip(const Rect& r) override;
    /// Removes the last clip rectangle.
    void pop_clip() override;
    /// Gives the number of draw calls since the start of the frame.
    [[nodiscard]] std::size_t draw_count() const noexcept override { return count_; }

private:
    /// Adds a paint to the scene on top of the clip stack.
    void add(tvg::Paint* paint);
    /// Sets the stroke of a shape.
    static void apply_stroke(tvg::Shape* shape, const Stroke& stroke);
    /// Adds the steps of a path to a ThorVG shape.
    void append(tvg::Shape* shape, const Path& path);

    std::vector<tvg::Scene*> stack_;
    std::vector<tvg::PathCommand> cmds_;
    std::vector<tvg::Point> pts_;
    std::size_t count_{0};
};

}  // namespace dc::ui::detail
