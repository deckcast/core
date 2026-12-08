// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/root.hpp>

#include <algorithm>
#include <limits>
#include <vector>

namespace dc::ui {

namespace {

/// Adds the focusable, visible and enabled widgets of a tree to a list, in tree order.
void collect_focusable(Widget* w, std::vector<Widget*>& out) {
    if (!w->visible()) {
        return;
    }
    if (w->focusable() && w->enabled()) {
        out.push_back(w);
    }
    for (const auto& c : w->children()) {
        collect_focusable(c.get(), out);
    }
}

}  // namespace

/// Makes a root with a theme and a font.
Root::Root(Theme theme, std::shared_ptr<Font> font) : ctx_(theme, std::move(font)) {}

/// Frees the content.
Root::~Root() {
    focused_ = hovered_ = captured_ = nullptr;
    if (content_) {
        content_->attach(nullptr);
    }
    content_.reset();
}

/// Replaces the content widget.
void Root::replace_content(std::unique_ptr<Widget> content) {
    focused_ = hovered_ = captured_ = nullptr;
    if (content_) {
        content_->attach(nullptr);
    }
    content_ = std::move(content);
    if (content_) {
        content_->parent_ = nullptr;
        content_->attach(this);
    }
    ctx_.invalidate_layout();
}

/// Removes a widget that is being freed from the focus, hover and capture state.
void Root::forget(Widget* widget) noexcept {
    if (focused_ == widget) {
        focused_ = nullptr;
    }
    if (hovered_ == widget) {
        hovered_ = nullptr;
    }
    if (captured_ == widget) {
        captured_ = nullptr;
    }
}

/// Puts the content in a window of a size, in logical pixels.
void Root::layout(Size size) {
    size_ = size;
    if (content_) {
        content_->arrange(ctx_, Rect::from({0, 0}, size));
    }
    ctx_.relayout_ = false;
    ctx_.repaint_ = true;
}

/// Paints the page background, the content and the focus ring.
void Root::paint(Painter& painter) {
    if (ctx_.needs_layout()) {
        layout(size_);
    }
    const Theme& t = ctx_.theme();
    painter.fill_rect(Rect::from({0, 0}, size_), t.colors.page);
    if (content_) {
        content_->paint_tree(painter, ctx_);
    }
    if (focused_ != nullptr && focus_visible_) {
        const float w = t.metrics.focus_width;
        const Rect ring = focused_->bounds().inset(-(w + 1));
        painter.stroke_rect(ring, Stroke{t.colors.focus, w}, t.metrics.radius + w + 1);
    }
    ctx_.repaint_ = false;
}

/// Changes the widget under the pointer and updates the hover flags.
void Root::set_hovered(Widget* widget) {
    if (widget == hovered_) {
        return;
    }
    if (hovered_ != nullptr) {
        hovered_->hovered_ = false;
    }
    hovered_ = widget;
    if (hovered_ != nullptr) {
        hovered_->hovered_ = true;
    }
    ctx_.invalidate();
}

/// Sends a pointer event to the widget under the pointer, or to the widget that has the capture.
bool Root::dispatch(const PointerEvent& event) {
    if (!content_) {
        return false;
    }
    if (ctx_.needs_layout()) {
        layout(size_);
    }
    if (event.type == PointerType::leave) {
        if (captured_ == nullptr) {
            set_hovered(nullptr);
        }
        return false;
    }

    Widget* hit = content_->hit_test(event.position);
    // A disabled widget and its children get no input. Give the event to the nearest enabled parent instead.
    while (hit != nullptr && !hit->enabled()) {
        hit = hit->parent();
    }
    if (captured_ == nullptr) {
        set_hovered(hit);
    }

    Widget* target = captured_ != nullptr ? captured_ : hit;
    if (event.type == PointerType::down && captured_ == nullptr) {
        if (event.button == PointerButton::left) {
            captured_ = hit;
            if (hit != nullptr) {
                hit->pressed_ = true;
            }
        }
        // Focus goes to the nearest focusable widget at the pointer. The ring does not show for pointer focus.
        Widget* f = hit;
        while (f != nullptr && !f->focusable()) {
            f = f->parent();
        }
        set_focus(f, false);
    }

    // Bubble from the target up to the first widget that uses the event.
    bool used = false;
    for (Widget* w = target; w != nullptr && !used; w = w->parent()) {
        used = w->on_pointer(ctx_, event);
        if (w == captured_) {
            break;  // A captured widget gets the event alone.
        }
    }

    if (event.type == PointerType::up && event.button == PointerButton::left && captured_ != nullptr) {
        captured_->pressed_ = false;
        captured_ = nullptr;
        set_hovered(hit);
        ctx_.invalidate();
    }
    return used;
}

/// Sends a key event to the focused widget. Tab and Shift+Tab move the focus when the widget does not use them.
bool Root::dispatch(const KeyEvent& event) {
    // The focused widget gets the key first. When it does not use the key, each parent gets it, so that a scroll
    // view can use Page Up and Page Down while a widget in it has the focus.
    for (Widget* w = focused_; w != nullptr; w = w->parent()) {
        if (w->enabled() && w->on_key(ctx_, event)) {
            return true;
        }
    }
    if (event.type == KeyType::down && event.key == Key::tab) {
        focus_next((event.modifiers & mod_shift) != 0);
        return true;
    }
    return false;
}

/// Runs the per-frame animation of all widgets.
bool Root::tick(double now_seconds) {
    ctx_.now_ = now_seconds;
    ctx_.tick_at_ = std::numeric_limits<double>::infinity();
    bool repaint = false;
    std::vector<Widget*> stack;
    if (content_) {
        stack.push_back(content_.get());
    }
    while (!stack.empty()) {
        Widget* w = stack.back();
        stack.pop_back();
        if (!w->visible()) {
            continue;
        }
        repaint = w->on_tick(ctx_) || repaint;
        for (const auto& c : w->children()) {
            stack.push_back(c.get());
        }
    }
    if (repaint) {
        ctx_.invalidate();
    }
    return ctx_.needs_repaint();
}

/// Gives the focus to a widget, or removes the focus with nullptr.
void Root::set_focus(Widget* widget, bool keyboard) {
    focus_visible_ = keyboard && widget != nullptr;
    if (widget == focused_) {
        ctx_.invalidate();
        return;
    }
    if (focused_ != nullptr) {
        focused_->focused_ = false;
    }
    focused_ = widget;
    if (focused_ != nullptr) {
        focused_->focused_ = true;
        if (keyboard) {
            // Scroll each parent so that the widget is visible. A parent that moves its content changes the
            // bounds of the widget, so each parent gets the bounds after the moves of the parents below it.
            for (Widget* p = focused_->parent(); p != nullptr; p = p->parent()) {
                p->reveal(ctx_, focused_->bounds());
            }
        }
    }
    ctx_.invalidate();
}

/// Moves the focus to the next focusable widget, or to the previous one when backward is true.
void Root::focus_next(bool backward) {
    std::vector<Widget*> order;
    if (content_) {
        collect_focusable(content_.get(), order);
    }
    if (order.empty()) {
        set_focus(nullptr);
        return;
    }
    std::size_t index = 0;
    const auto it = std::find(order.begin(), order.end(), focused_);
    if (it == order.end()) {
        index = backward ? order.size() - 1 : 0;
    } else {
        const auto pos = static_cast<std::size_t>(it - order.begin());
        index = backward ? (pos + order.size() - 1) % order.size() : (pos + 1) % order.size();
    }
    set_focus(order[index], true);
}

}  // namespace dc::ui
