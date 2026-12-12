// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A view that scrolls its content up and down.

#include <memory>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// Shows one content widget in a smaller area and scrolls it vertically. The content gets the width of the view and
/// its measured height. The wheel scrolls smoothly, the scroll bar can be dragged, and Page Up, Page Down, Home, End
/// and the arrow keys scroll when no widget in the view uses them. Give the view a fixed height or a flex value, so
/// that it does not grow to the height of its content.
class ScrollView : public Widget {
public:
    /// The distance of one wheel line, in logical pixels.
    static constexpr f32 line_step = 40.0f;

    /// Makes an empty view.
    ScrollView() = default;

    /// Sets the content widget and gives a reference to it.
    template <class T>
    T& set_content(std::unique_ptr<T> content) {
        clear_children();
        return add(std::move(content));
    }

    /// Gives the scroll position: the distance from the top of the content to the top of the view.
    [[nodiscard]] f32 offset() const noexcept { return offset_; }

    /// Gives the largest scroll position. It is 0 when the content fits, or is less than half a pixel too tall.
    [[nodiscard]] f32 max_offset() const noexcept;

    /// Scrolls to a position. With animate, the view moves there smoothly in the next frames.
    void scroll_to(Context& ctx, f32 offset, bool animate = false);

    /// Gives Role::scroll_view.
    [[nodiscard]] Role role() const noexcept override { return Role::scroll_view; }

protected:
    /// Gives the width of the content and a height of at most the available height.
    [[nodiscard]] Size measure_content(Context& ctx, Size available) override;
    /// Puts the content at the scroll position.
    void arrange_content(Context& ctx) override;
    /// Clips the content to the view.
    [[nodiscard]] bool clips_children() const noexcept override { return true; }
    /// Takes the points on the scroll bar.
    [[nodiscard]] bool takes_point(Point p) const noexcept override;
    /// Paints the scroll bar over the content.
    void paint_over(Painter& painter, Context& ctx) const override;
    /// Scrolls with the wheel, and drags or pages with the scroll bar.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Scrolls with Page Up, Page Down, Home, End and the arrow keys.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Moves the content towards the target position of a smooth scroll.
    bool on_tick(Context& ctx) override;
    /// Scrolls so that a rectangle is visible.
    void reveal(Context& ctx, const Rect& r) override;

private:
    /// Gives the area of the scroll bar at the right edge.
    [[nodiscard]] Rect bar_rect() const noexcept;
    /// Gives the area of the thumb in the scroll bar.
    [[nodiscard]] Rect thumb_rect() const noexcept;
    /// Limits a position to the range from 0 to max_offset.
    [[nodiscard]] f32 clamp(f32 offset) const noexcept;
    /// Sets the position at once, puts the content there and asks for a repaint.
    void move_to(Context& ctx, f32 offset);

    f32 offset_{0};
    f32 target_{0};
    f32 content_height_{0};
    f32 drag_start_y_{0};
    f32 drag_start_offset_{0};
    f64 last_tick_{0};
    bool dragging_{false};
    bool bar_hovered_{false};
};

}  // namespace dc::ui
