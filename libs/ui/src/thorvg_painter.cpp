// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "thorvg_painter.hpp"

#include <algorithm>
#include <mutex>

namespace dc::ui::detail {

namespace {

std::mutex g_engine_mutex;
int g_engine_users = 0;

/// Sets the fill color of a shape.
void set_fill(tvg::Shape* s, Color c) {
    s->fill(c.r, c.g, c.b, c.a);
}

}  // namespace

/// Starts ThorVG the first time.
ThorvgEngine::ThorvgEngine() {
    const std::lock_guard lock(g_engine_mutex);
    if (g_engine_users++ == 0) {
        // No worker threads: the UI thread renders, and the output does not depend on thread timing.
        tvg::Initializer::init(0);
    }
}

/// Stops ThorVG after the last object is freed.
ThorvgEngine::~ThorvgEngine() {
    const std::lock_guard lock(g_engine_mutex);
    if (--g_engine_users == 0) {
        tvg::Initializer::term();
    }
}

/// Starts a new frame. The scale goes from logical to physical pixels.
void ThorvgPainter::begin(float scale) {
    if (!stack_.empty()) {
        tvg::Paint::rel(stack_.front());  // The last frame was not finished: free its scene.
    }
    stack_.clear();
    tvg::Scene* root = tvg::Scene::gen();
    root->scale(scale);
    stack_.push_back(root);
    count_ = 0;
}

/// Gives the scene of the frame to the caller, who then owns it.
tvg::Scene* ThorvgPainter::finish() {
    tvg::Scene* root = stack_.empty() ? nullptr : stack_.front();
    stack_.clear();
    return root;
}

/// Adds a paint to the scene on top of the clip stack.
void ThorvgPainter::add(tvg::Paint* paint) {
    stack_.back()->add(paint);
    ++count_;
}

/// Sets the stroke of a shape.
void ThorvgPainter::apply_stroke(tvg::Shape* shape, const Stroke& stroke) {
    shape->strokeWidth(stroke.width);
    shape->strokeFill(stroke.color.r, stroke.color.g, stroke.color.b, stroke.color.a);
    shape->strokeCap(stroke.cap == LineCap::round ? tvg::StrokeCap::Round : tvg::StrokeCap::Butt);
    shape->strokeJoin(tvg::StrokeJoin::Round);
    if (stroke.dash > 0) {
        const float pattern[2] = {stroke.dash, stroke.dash};
        shape->strokeDash(pattern, 2);
    }
}

/// Adds the steps of a path to a ThorVG shape.
void ThorvgPainter::append(tvg::Shape* shape, const Path& path) {
    cmds_.clear();
    pts_.clear();
    for (PathVerb v : path.verbs()) {
        switch (v) {
            case PathVerb::move: cmds_.push_back(tvg::PathCommand::MoveTo); break;
            case PathVerb::line: cmds_.push_back(tvg::PathCommand::LineTo); break;
            case PathVerb::cubic: cmds_.push_back(tvg::PathCommand::CubicTo); break;
            case PathVerb::close: cmds_.push_back(tvg::PathCommand::Close); break;
        }
    }
    for (const Point& p : path.points()) {
        pts_.push_back({p.x, p.y});
    }
    shape->appendPath(cmds_.data(), static_cast<std::uint32_t>(cmds_.size()), pts_.data(),
                      static_cast<std::uint32_t>(pts_.size()));
}

/// Fills a rectangle.
void ThorvgPainter::fill_rect(const Rect& r, Color color, float radius) {
    if (r.empty() || color.a == 0) {
        return;
    }
    auto* s = tvg::Shape::gen();
    const float rad = std::clamp(radius, 0.0f, std::min(r.width, r.height) / 2);
    s->appendRect(r.x, r.y, r.width, r.height, rad, rad);
    set_fill(s, color);
    add(s);
}

/// Draws the border of a rectangle, inside the rectangle.
void ThorvgPainter::stroke_rect(const Rect& r, const Stroke& stroke, float radius) {
    const float half = stroke.width / 2;
    const Rect in = r.inset(half);
    if (in.width <= 0 || in.height <= 0 || stroke.color.a == 0) {
        return;
    }
    auto* s = tvg::Shape::gen();
    const float rad = std::clamp(radius - half, 0.0f, std::min(in.width, in.height) / 2);
    s->appendRect(in.x, in.y, in.width, in.height, rad, rad);
    apply_stroke(s, stroke);
    add(s);
}

/// Fills a circle.
void ThorvgPainter::fill_circle(Point center, float radius, Color color) {
    auto* s = tvg::Shape::gen();
    s->appendCircle(center.x, center.y, radius, radius);
    set_fill(s, color);
    add(s);
}

/// Draws the outline of a circle.
void ThorvgPainter::stroke_circle(Point center, float radius, const Stroke& stroke) {
    auto* s = tvg::Shape::gen();
    s->appendCircle(center.x, center.y, radius, radius);
    apply_stroke(s, stroke);
    add(s);
}

/// Draws an arc.
void ThorvgPainter::stroke_arc(Point center, float radius, float start_deg, float sweep_deg, const Stroke& stroke) {
    if (sweep_deg == 0) {
        return;
    }
    Path p;
    p.add_arc(center, radius, start_deg, sweep_deg);
    stroke_path(p, stroke);
}

/// Draws a straight line.
void ThorvgPainter::stroke_line(Point a, Point b, const Stroke& stroke) {
    auto* s = tvg::Shape::gen();
    s->moveTo(a.x, a.y);
    s->lineTo(b.x, b.y);
    apply_stroke(s, stroke);
    add(s);
}

/// Fills a path.
void ThorvgPainter::fill_path(const Path& path, Color color) {
    if (path.empty()) {
        return;
    }
    auto* s = tvg::Shape::gen();
    append(s, path);
    set_fill(s, color);
    add(s);
}

/// Draws the outline of a path.
void ThorvgPainter::stroke_path(const Path& path, const Stroke& stroke) {
    if (path.empty()) {
        return;
    }
    auto* s = tvg::Shape::gen();
    append(s, path);
    apply_stroke(s, stroke);
    add(s);
}

/// Draws shaped text: one ThorVG shape holds the outlines of all glyphs of the run.
void ThorvgPainter::draw_text(const TextRun& run, Point origin, Color color) {
    if (run.font == nullptr || run.glyphs.empty()) {
        return;
    }
    auto& font = const_cast<Font&>(*run.font);
    const float k = run.style.size / font.units_per_em();
    cmds_.clear();
    pts_.clear();
    for (const Glyph& g : run.glyphs) {
        const Path& outline = font.outline(g.id, run.style);
        for (PathVerb v : outline.verbs()) {
            switch (v) {
                case PathVerb::move: cmds_.push_back(tvg::PathCommand::MoveTo); break;
                case PathVerb::line: cmds_.push_back(tvg::PathCommand::LineTo); break;
                case PathVerb::cubic: cmds_.push_back(tvg::PathCommand::CubicTo); break;
                case PathVerb::close: cmds_.push_back(tvg::PathCommand::Close); break;
            }
        }
        const float gx = origin.x + g.x;
        const float gy = origin.y + g.y;
        for (const Point& p : outline.points()) {
            pts_.push_back({gx + p.x * k, gy - p.y * k});
        }
    }
    if (cmds_.empty()) {
        return;
    }
    auto* s = tvg::Shape::gen();
    s->appendPath(cmds_.data(), static_cast<std::uint32_t>(cmds_.size()), pts_.data(),
                  static_cast<std::uint32_t>(pts_.size()));
    set_fill(s, color);
    add(s);
}

/// Limits the drawing to a rectangle.
void ThorvgPainter::push_clip(const Rect& r) {
    auto* scene = tvg::Scene::gen();
    auto* clipper = tvg::Shape::gen();
    clipper->appendRect(r.x, r.y, std::max(0.0f, r.width), std::max(0.0f, r.height));
    scene->clip(clipper);
    stack_.back()->add(scene);
    stack_.push_back(scene);
}

/// Removes the last clip rectangle.
void ThorvgPainter::pop_clip() {
    if (stack_.size() > 1) {
        stack_.pop_back();
    }
}

}  // namespace dc::ui::detail
