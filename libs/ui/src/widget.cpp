// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/root.hpp>
#include <deckcast/ui/widget.hpp>

#include <algorithm>
#include <atomic>

namespace dc::ui {

/// Makes a context with a theme and a font.
Context::Context(Theme theme, std::shared_ptr<Font> font) : theme_(theme), font_(std::move(font)) {}

/// Changes the theme, and asks for a new layout and a repaint.
void Context::set_theme(const Theme& theme) noexcept {
    theme_ = theme;
    invalidate_layout();
}

/// Frees the widget and its children, and tells Root to forget it.
namespace {

/// Gives a new accessibility id. Ids start after the id of the window node.
AccessId next_access_id() noexcept {
    static std::atomic<AccessId> next{window_access_id + 1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

/// Gives the widget its accessibility id.
Widget::Widget() : access_id_(next_access_id()) {}

/// Frees the children, then tells Root to forget the widget.
Widget::~Widget() {
    children_.clear();
    if (root_ != nullptr) {
        root_->forget(this);
    }
}

/// Adds a child at the end.
void Widget::adopt(std::unique_ptr<Widget> child) {
    child->parent_ = this;
    child->attach(root_);
    children_.push_back(std::move(child));
    if (root_ != nullptr) {
        root_->context().invalidate_layout();
    }
}

/// Sets the Root of this widget and of all its children.
void Widget::attach(Root* root) noexcept {
    root_ = root;
    for (auto& c : children_) {
        c->attach(root);
    }
}

/// Removes all children.
void Widget::clear_children() noexcept {
    children_.clear();
    if (root_ != nullptr) {
        root_->context().invalidate_layout();
    }
}

/// Takes a child out of the widget and gives it to the caller.
std::unique_ptr<Widget> Widget::remove_child(Widget* child) noexcept {
    const auto it = std::find_if(children_.begin(), children_.end(),
                                 [child](const std::unique_ptr<Widget>& c) { return c.get() == child; });
    if (it == children_.end()) {
        return nullptr;
    }
    std::unique_ptr<Widget> out = std::move(*it);
    children_.erase(it);
    out->forget_tree();
    out->attach(nullptr);
    out->parent_ = nullptr;
    if (root_ != nullptr) {
        root_->context().invalidate_layout();
    }
    return out;
}

/// Tells Root to forget this widget and all its children.
void Widget::forget_tree() noexcept {
    for (auto& c : children_) {
        c->forget_tree();
    }
    if (root_ != nullptr) {
        root_->forget(this);
    }
}

/// Gives the size that the widget wants. Widgets with a fixed size give that size.
Size Widget::measure(Context& ctx, Size available) {
    if (!visible_) {
        return {};
    }
    if (fixed_.width > 0 && fixed_.height > 0) {
        return fixed_;
    }
    Size s = measure_content(ctx, available);
    if (fixed_.width > 0) {
        s.width = fixed_.width;
    }
    if (fixed_.height > 0) {
        s.height = fixed_.height;
    }
    return s;
}

/// Gives the size that the content wants. The default is the largest child size.
Size Widget::measure_content(Context& ctx, Size available) {
    Size s{};
    for (auto& c : children_) {
        const Size cs = c->measure(ctx, available);
        s.width = std::max(s.width, cs.width);
        s.height = std::max(s.height, cs.height);
    }
    return s;
}

/// Puts the widget, and then its children, in a rectangle.
void Widget::arrange(Context& ctx, const Rect& r) {
    bounds_ = r;
    arrange_content(ctx);
}

/// Puts the children in the bounds. The default gives each child the full bounds.
void Widget::arrange_content(Context& ctx) {
    for (auto& c : children_) {
        c->arrange(ctx, bounds_);
    }
}

/// Paints the widget and then its children. Hidden widgets paint nothing.
void Widget::paint_tree(Painter& painter, Context& ctx) const {
    paint_visible(painter, ctx, nullptr);
}

/// Paints the widget and the children that touch the visible area. A null area means no limit.
void Widget::paint_visible(Painter& painter, Context& ctx, const Rect* visible) const {
    if (!visible_ || bounds_.empty()) {
        return;
    }
    // A widget outside the clip of a scrolled parent costs nothing, at any depth.
    if (visible != nullptr && bounds_.intersect(*visible).empty()) {
        return;
    }
    paint(painter, ctx);
    if (clips_children()) {
        const Rect area = visible != nullptr ? bounds_.intersect(*visible) : bounds_;
        painter.push_clip(bounds_);
        for (const auto& c : children_) {
            c->paint_visible(painter, ctx, &area);
        }
        painter.pop_clip();
    } else {
        for (const auto& c : children_) {
            c->paint_visible(painter, ctx, visible);
        }
    }
    paint_over(painter, ctx);
}

/// Moves a widget and all its children by a distance, without a new layout.
void Widget::translate(Widget& widget, Point delta) noexcept {
    widget.bounds_.x += delta.x;
    widget.bounds_.y += delta.y;
    for (const auto& c : widget.children_) {
        translate(*c, delta);
    }
}

/// Lets the children have every point.
bool Widget::takes_point(Point) const noexcept {
    return false;
}

/// Paints nothing over the children.
void Widget::paint_over(Painter&, Context&) const {}

/// Does nothing, because a plain widget does not scroll.
void Widget::reveal(Context&, const Rect&) {}

/// Paints the widget itself. The default paints nothing.
void Widget::paint(Painter&, Context&) const {}

/// Handles a pointer event. The default uses nothing.
bool Widget::on_pointer(Context&, const PointerEvent&) {
    return false;
}

/// Handles a key event. The default uses nothing.
bool Widget::on_key(Context&, const KeyEvent&) {
    return false;
}

/// Uses no composed text.
bool Widget::on_composition(Context&, const CompositionEvent&) {
    return false;
}

/// Fills the node from the role, the name, the value and the state of the widget.
void Widget::describe(AccessNode& node) const {
    node.id = access_id_;
    node.role = role();
    node.name = accessible_name();
    node.value = accessible_value();
    node.bounds = bounds_;
    node.focusable = focusable();
    node.disabled = !enabled();
    switch (node.role) {
        case Role::button:
        case Role::toggle:
        case Role::check_box:
        case Role::radio:
        case Role::combo_box: node.clickable = true; break;
        default: break;
    }
}

/// Runs the action with the keys that the widget already handles.
bool Widget::on_access_action(Context& ctx, const AccessRequest& request) {
    /// Sends a key press and release to the widget itself.
    const auto press = [&](Key k) {
        KeyEvent e;
        e.key = k;
        const bool used = on_key(ctx, e);
        e.type = KeyType::up;
        return on_key(ctx, e) || used;
    };
    switch (request.action) {
        case AccessAction::focus:
            if (!focusable()) {
                return false;
            }
            ctx.root().set_focus(this, true);
            return true;
        case AccessAction::click:
            if (focusable()) {
                ctx.root().set_focus(this, true);
            }
            return press(Key::space);
        case AccessAction::increment: return press(Key::up);
        case AccessAction::decrement: return press(Key::down);
        case AccessAction::set_value: return false;
        case AccessAction::show_context_menu: return on_context_menu(ctx, Point{bounds_.x + 8, bounds_.bottom()});
    }
    return false;
}

/// Gives the bounds: a widget without a caret has the candidate window below it.
Rect Widget::caret_rect(Context&) const {
    return bounds();
}

/// Calls the function from set_context_menu, when there is one.
bool Widget::on_context_menu(Context& ctx, Point p) {
    if (!context_menu_) {
        return false;
    }
    context_menu_(ctx, p);
    return true;
}

/// Is called on each frame. The default needs no repaint.
bool Widget::on_tick(Context&) {
    return false;
}

/// Tells if the widget and all its parents are enabled.
bool Widget::enabled() const noexcept {
    for (const Widget* w = this; w != nullptr; w = w->parent_) {
        if (!w->enabled_) {
            return false;
        }
    }
    return true;
}

/// Finds the deepest visible widget at a point, or nullptr. Later children are on top.
Widget* Widget::hit_test(Point p) noexcept {
    if (!visible_ || !bounds_.contains(p)) {
        return nullptr;
    }
    if (takes_point(p)) {
        return this;
    }
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        if (Widget* hit = (*it)->hit_test(p)) {
            return hit;
        }
    }
    return this;
}

}  // namespace dc::ui
