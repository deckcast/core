// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/scroll.hpp>

#include <algorithm>
#include <cmath>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/painter.hpp>

namespace dc::ui {

namespace {

/// The height that the content gets to measure itself, which is more than any real content.
constexpr float unlimited = 1.0e6f;
/// The width of the scroll bar, and its width while the pointer is on it.
constexpr float bar_width = 6.0f;
constexpr float bar_width_hot = 10.0f;
/// The space between the scroll bar and the edges of the view.
constexpr float bar_margin = 3.0f;
/// The smallest height of the thumb.
constexpr float min_thumb = 24.0f;
/// How fast a smooth scroll closes the distance to its target: the part of the distance left after t seconds is
/// exp(-speed × t).
constexpr double smooth_speed = 18.0;
/// The space that reveal leaves between a revealed rectangle and the edge of the view.
constexpr float reveal_margin = 8.0f;

}  // namespace

/// Gives the largest scroll position.
float ScrollView::max_offset() const noexcept {
    // Less than half a pixel of overflow comes from rounding in the layout, so it does not scroll.
    const float over = content_height_ - bounds().height;
    return over > 0.5f ? over : 0.0f;
}

/// Limits a position to the range from 0 to max_offset.
float ScrollView::clamp(float offset) const noexcept {
    return std::clamp(offset, 0.0f, max_offset());
}

/// Scrolls to a position, at once or smoothly.
void ScrollView::scroll_to(Context& ctx, float offset, bool animate) {
    target_ = clamp(offset);
    last_tick_ = ctx.now();
    if (animate) {
        ctx.invalidate();
    } else {
        move_to(ctx, target_);
    }
}

/// Sets the position, puts the content there and asks for a repaint.
void ScrollView::move_to(Context& ctx, float offset) {
    const float next = clamp(offset);
    if (next == offset_) {
        return;
    }
    // Only the position changes, so the content moves as it is: no new measure, and the cost does not grow with
    // the text in the content.
    if (!children().empty()) {
        translate(*children().front(), {0, offset_ - next});
    }
    offset_ = next;
    ctx.invalidate();
}

/// Measures the content with no height limit, and gives at most the available height.
Size ScrollView::measure_content(Context& ctx, Size available) {
    if (children().empty()) {
        return {};
    }
    const Size c = children().front()->measure(ctx, {available.width, unlimited});
    return {c.width, std::min(c.height, available.height)};
}

/// Measures the content at the width of the view, and puts it at the scroll position.
void ScrollView::arrange_content(Context& ctx) {
    if (children().empty()) {
        content_height_ = 0;
        return;
    }
    Widget& content = *children().front();
    const Rect& b = bounds();
    content_height_ = content.measure(ctx, {b.width, unlimited}).height;
    offset_ = clamp(offset_);
    target_ = clamp(target_);
    content.arrange(ctx, {b.x, b.y - offset_, b.width, std::max(content_height_, b.height)});
}

/// Gives the area of the scroll bar, or an empty area when the content fits.
Rect ScrollView::bar_rect() const noexcept {
    if (max_offset() <= 0) {
        return {};
    }
    const Rect& b = bounds();
    const float w = (bar_hovered_ || dragging_) ? bar_width_hot : bar_width;
    return {b.right() - w - bar_margin, b.y + bar_margin, w, std::max(0.0f, b.height - 2 * bar_margin)};
}

/// Gives the area of the thumb. Its height shows the part of the content that is visible.
Rect ScrollView::thumb_rect() const noexcept {
    const Rect bar = bar_rect();
    if (bar.empty()) {
        return {};
    }
    const float h = std::max(min_thumb, bar.height * bounds().height / content_height_);
    const float travel = bar.height - h;
    const float y = bar.y + travel * (offset_ / max_offset());
    return {bar.x, y, bar.width, h};
}

/// Takes the points on the scroll bar, so that the content under it does not get them. The area is a little wider
/// than the bar, so that the bar is easy to hit.
bool ScrollView::takes_point(Point p) const noexcept {
    if (max_offset() <= 0) {
        return false;
    }
    const Rect& b = bounds();
    return p.x >= b.right() - bar_width_hot - 2 * bar_margin;
}

/// Paints the thumb. The track is not painted, so that the bar does not take space from the content.
void ScrollView::paint_over(Painter& painter, Context& ctx) const {
    const Rect thumb = thumb_rect();
    if (thumb.empty()) {
        return;
    }
    const Palette& c = ctx.theme().colors;
    const Color color = (bar_hovered_ || dragging_) ? c.text_muted : c.line_strong;
    painter.fill_rect(thumb, color, thumb.width / 2);
}

/// Scrolls with the wheel. On the bar, a press on the thumb starts a drag, and a press above or below it moves one
/// page.
bool ScrollView::on_pointer(Context& ctx, const PointerEvent& e) {
    switch (e.type) {
        case PointerType::wheel:
            if (max_offset() <= 0 || e.wheel.y == 0) {
                return false;
            }
            scroll_to(ctx, target_ + e.wheel.y * line_step, true);
            return true;
        case PointerType::down: {
            if (e.button != PointerButton::left || !takes_point(e.position)) {
                return false;
            }
            const Rect thumb = thumb_rect();
            if (e.position.y >= thumb.y && e.position.y <= thumb.bottom()) {
                dragging_ = true;
                drag_start_y_ = e.position.y;
                drag_start_offset_ = offset_;
                ctx.invalidate();
            } else {
                const float page = std::max(line_step, bounds().height - line_step);
                scroll_to(ctx, target_ + (e.position.y < thumb.y ? -page : page), true);
            }
            return true;
        }
        case PointerType::move: {
            const bool hot = takes_point(e.position);
            if (hot != bar_hovered_) {
                bar_hovered_ = hot;
                ctx.invalidate();
            }
            if (!dragging_) {
                return false;
            }
            const Rect bar = bar_rect();
            const float travel = bar.height - thumb_rect().height;
            if (travel > 0) {
                const float offset = drag_start_offset_ + (e.position.y - drag_start_y_) * max_offset() / travel;
                target_ = clamp(offset);
                move_to(ctx, target_);
            }
            return true;
        }
        case PointerType::up:
            if (dragging_) {
                dragging_ = false;
                ctx.invalidate();
                return true;
            }
            return false;
        case PointerType::leave:
            if (bar_hovered_) {
                bar_hovered_ = false;
                ctx.invalidate();
            }
            return false;
    }
    return false;
}

/// Scrolls by a line with the arrow keys, by a page with Page Up and Page Down, and to the ends with Home and End.
bool ScrollView::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down || max_offset() <= 0) {
        return false;
    }
    const float page = std::max(line_step, bounds().height - line_step);
    switch (e.key) {
        case Key::up: scroll_to(ctx, target_ - line_step, true); return true;
        case Key::down: scroll_to(ctx, target_ + line_step, true); return true;
        case Key::page_up: scroll_to(ctx, target_ - page, true); return true;
        case Key::page_down: scroll_to(ctx, target_ + page, true); return true;
        case Key::home: scroll_to(ctx, 0, true); return true;
        case Key::end: scroll_to(ctx, max_offset(), true); return true;
        default: return false;
    }
}

/// Closes a part of the distance to the target that depends on the time since the last frame.
bool ScrollView::on_tick(Context& ctx) {
    const double now = ctx.now();
    const double dt = std::clamp(now - last_tick_, 0.0, 0.1);
    last_tick_ = now;
    const float distance = target_ - offset_;
    if (std::abs(distance) < 0.5f) {
        if (distance != 0) {
            move_to(ctx, target_);
            return true;
        }
        return false;
    }
    const auto keep = static_cast<float>(std::exp(-smooth_speed * dt));
    move_to(ctx, target_ - distance * keep);
    return true;
}

/// Scrolls at once by the smallest distance that shows the rectangle, with a small margin.
void ScrollView::reveal(Context& ctx, const Rect& r) {
    const Rect& b = bounds();
    float offset = offset_;
    if (r.y < b.y) {
        offset -= b.y - r.y + reveal_margin;
    } else if (r.bottom() > b.bottom()) {
        offset += std::min(r.bottom() - b.bottom() + reveal_margin, r.y - b.y);
    } else {
        return;
    }
    target_ = clamp(offset);
    move_to(ctx, target_);
}

}  // namespace dc::ui
