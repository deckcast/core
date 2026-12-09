// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/root.hpp>

#include <deckcast/ui/popup.hpp>

#include <algorithm>
#include <cmath>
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
Root::Root(Theme theme, std::shared_ptr<Font> font) : ctx_(theme, std::move(font)) {
    ctx_.root_ = this;
}

/// Frees the popups and the content. The widgets are detached first, so that they do not call forget on a Root
/// that is being freed.
Root::~Root() {
    focused_ = hovered_ = captured_ = tooltip_for_ = nullptr;
    for (auto& p : popups_) {
        p.widget->attach(nullptr);
    }
    for (auto& w : closed_) {
        w->attach(nullptr);
    }
    if (content_) {
        content_->attach(nullptr);
    }
    popups_.clear();
    closed_.clear();
    content_.reset();
}

/// Replaces the content widget.
void Root::replace_content(std::unique_ptr<Widget> content) {
    focused_ = hovered_ = captured_ = tooltip_for_ = nullptr;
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

/// Removes a widget that is being freed from the focus, hover, capture, tooltip and popup state.
void Root::forget(Widget* widget) noexcept {
    // Clear the state flags too, for a widget that leaves the tree with Widget::remove_child.
    widget->hovered_ = widget->pressed_ = widget->focused_ = false;
    if (focused_ == widget) {
        focused_ = nullptr;
    }
    if (hovered_ == widget) {
        hovered_ = nullptr;
    }
    if (captured_ == widget) {
        captured_ = nullptr;
    }
    if (drop_target_ == widget) {
        widget->drop_hovered_ = false;
        drop_target_ = nullptr;
    }
    if (tooltip_for_ == widget) {
        tooltip_for_ = nullptr;
        close_tooltip();
    }
    for (auto& p : popups_) {
        if (p.restore_focus == widget) {
            p.restore_focus = nullptr;
        }
    }
}

/// Puts the content in a window of a size, in logical pixels, then puts each popup next to its anchor.
void Root::layout(Size size) {
    size_ = size;
    if (content_) {
        content_->arrange(ctx_, Rect::from({0, 0}, size));
    }
    for (auto& p : popups_) {
        place_popup(p);
    }
    ctx_.relayout_ = false;
    ctx_.repaint_ = true;
}

/// Paints the focus ring around the focused widget.
void Root::paint_focus_ring(Painter& painter) const {
    const Theme& t = ctx_.theme();
    const float w = t.metrics.focus_width;
    const Rect ring = focused_->bounds().inset(-(w + 1));
    painter.stroke_rect(ring, Stroke{t.colors.focus, w}, t.metrics.radius + w + 1);
}

/// Paints the page background, the content, the popups and the focus ring. The ring is on the layer of the
/// focused widget, so that a popup above it hides it.
void Root::paint(Painter& painter) {
    free_closed();
    if (ctx_.needs_layout()) {
        layout(size_);
    }
    const Theme& t = ctx_.theme();
    painter.fill_rect(Rect::from({0, 0}, size_), t.colors.page);
    const bool ring = focused_ != nullptr && focus_visible_;
    const std::ptrdiff_t focus_layer = ring ? layer_of(focused_) : -2;
    if (content_) {
        content_->paint_tree(painter, ctx_);
    }
    if (focus_layer == -1) {
        paint_focus_ring(painter);
    }
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        const Popup& p = popups_[i];
        if (p.options.modal) {
            painter.fill_rect(Rect::from({0, 0}, size_), Color{0, 0, 0, 255}.with_alpha(0.45f));
        }
        p.widget->paint_tree(painter, ctx_);
        if (focus_layer == static_cast<std::ptrdiff_t>(i)) {
            paint_focus_ring(painter);
        }
    }
    if (drop_target_ != nullptr) {
        // The ring of a drop target: the product color, outside the widget.
        const float w = t.metrics.focus_width;
        painter.stroke_rect(drop_target_->bounds().inset(-(w + 1)), Stroke{t.colors.accent, w},
                            t.metrics.radius + w + 1);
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
    update_tooltip();
    ctx_.invalidate();
}

/// Sends a pointer event to the widget under the pointer, or to the widget that has the capture.
/// A press outside the popups closes the popups that are not modal, and the content does not get it.
bool Root::dispatch(const PointerEvent& event) {
    if (!content_ && popups_.empty()) {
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

    std::ptrdiff_t layer = -1;
    Widget* hit = this->hit(event.position, layer);
    // A disabled widget and its children get no input. Give the event to the nearest enabled parent instead.
    while (hit != nullptr && !hit->enabled()) {
        hit = hit->parent();
    }
    if (captured_ == nullptr) {
        set_hovered(hit);
    }

    if (event.type == PointerType::down && captured_ == nullptr) {
        close_tooltip();
        tooltip_since_ = std::numeric_limits<double>::infinity();  // No tooltip again until the pointer moves on.
        // Close the popups above the layer of the press, from the lowest one that has no modal popup above it.
        std::size_t first = popups_.size();
        for (std::size_t i = popups_.size(); i-- > static_cast<std::size_t>(layer + 1);) {
            if (popups_[i].options.modal) {
                break;
            }
            first = i;
        }
        if (first < popups_.size()) {
            close_from(first);
            if (layer == -1) {
                free_closed();
                return true;  // The press only closed the menu: the content does not get it.
            }
        }
        if (hit == nullptr && layer >= 0) {
            free_closed();
            return true;  // A modal popup hid the point.
        }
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
    // A right press that no widget used opens the context menu of the nearest widget that has one.
    if (!used && event.type == PointerType::down && event.button == PointerButton::right) {
        for (Widget* w = target; w != nullptr && !used; w = w->parent()) {
            used = w->on_context_menu(ctx_, event.position);
        }
    }

    if (event.type == PointerType::up && event.button == PointerButton::left && captured_ != nullptr) {
        captured_->pressed_ = false;
        captured_ = nullptr;
        std::ptrdiff_t up_layer = -1;
        Widget* over = this->hit(event.position, up_layer);
        while (over != nullptr && !over->enabled()) {
            over = over->parent();
        }
        set_hovered(over);
        ctx_.invalidate();
    }
    free_closed();
    return used;
}

/// Sends a key event to the focused widget. Tab and Shift+Tab move the focus when the widget does not use them.
/// Esc closes the top popup, and the Menu key or Shift+F10 opens the context menu of the focused widget.
bool Root::dispatch(const KeyEvent& event) {
    const bool down = event.type == KeyType::down;
    if (down) {
        close_tooltip();
    }
    // A modal popup takes all keys: a widget below it does not get them.
    std::ptrdiff_t modal = -1;
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].options.modal) {
            modal = static_cast<std::ptrdiff_t>(i);
        }
    }
    Widget* start = focused_;
    if (start != nullptr && layer_of(start) < modal) {
        start = nullptr;
    }
    // The focused widget gets the key first. When it does not use the key, each parent gets it, so that a scroll
    // view can use Page Up and Page Down while a widget in it has the focus.
    bool used = false;
    for (Widget* w = start; w != nullptr && !used; w = w->parent()) {
        used = w->enabled() && w->on_key(ctx_, event);
    }
    if (!used && down) {
        const bool shift = (event.modifiers & mod_shift) != 0;
        if (event.key == Key::menu || (event.key == Key::f10 && shift)) {
            for (Widget* w = start; w != nullptr && !used; w = w->parent()) {
                const Rect& b = w->bounds();
                used = w->on_context_menu(ctx_, Point{b.x + 8, b.bottom()});
            }
        } else if (event.key == Key::escape && !popups_.empty()) {
            close_from(popups_.size() - 1);
            used = true;
        } else if (event.key == Key::tab) {
            focus_next(shift);
            used = true;
        }
    }
    free_closed();
    return used;
}

/// Runs the per-frame animation of all widgets, and shows the tooltip of the hovered widget when its time comes.
bool Root::tick(double now_seconds) {
    free_closed();
    ctx_.now_ = now_seconds;
    ctx_.tick_at_ = std::numeric_limits<double>::infinity();
    bool repaint = false;
    std::vector<Widget*> stack;
    if (content_) {
        stack.push_back(content_.get());
    }
    for (const auto& p : popups_) {
        stack.push_back(p.widget.get());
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
    if (tooltip_for_ != nullptr && std::isfinite(tooltip_since_) && captured_ == nullptr) {
        const bool shown = !popups_.empty() && popups_.back().tooltip;
        if (!shown) {
            if (tooltip_since_ < 0) {
                tooltip_since_ = now_seconds;
            }
            if (now_seconds - tooltip_since_ >= tooltip_delay - 1e-6) {  // Allow for rounding of the times.
                PopupOptions options;
                options.anchor = tooltip_for_->bounds();
                options.takes_focus = false;
                options.gap = 6;
                add_popup(std::make_unique<Tooltip>(tooltip_for_->tooltip(), options.anchor), std::move(options));
                popups_.back().tooltip = true;
                repaint = true;
            } else {
                ctx_.request_tick_at(tooltip_since_ + tooltip_delay);
            }
        }
    }
    free_closed();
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
        // End a composition in the old widget, so that its composed text does not stay on the screen.
        if (focused_->takes_text()) {
            focused_->on_composition(ctx_, CompositionEvent{});
        }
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

/// Sends composed text to the focused widget when it takes text and is not below a modal popup.
bool Root::dispatch(const CompositionEvent& event) {
    Widget* w = focused_;
    if (w == nullptr || !w->takes_text() || !w->enabled()) {
        return false;
    }
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].options.modal && layer_of(w) < static_cast<std::ptrdiff_t>(i)) {
            return false;
        }
    }
    return w->on_composition(ctx_, event);
}

namespace {

/// Finds the widget with an id in a tree.
Widget* find_in(Widget& w, AccessId id) noexcept {
    if (w.access_id() == id) {
        return &w;
    }
    for (const auto& c : w.children()) {
        if (Widget* found = find_in(*c, id)) {
            return found;
        }
    }
    return nullptr;
}

}  // namespace

/// Searches the popups from the top, then the content.
Widget* Root::find_access(AccessId id) const noexcept {
    for (auto it = popups_.rbegin(); it != popups_.rend(); ++it) {
        if (Widget* w = find_in(*it->widget, id)) {
            return w;
        }
    }
    return content_ ? find_in(*content_, id) : nullptr;
}

/// Runs the action on an enabled widget that a modal popup does not cover.
bool Root::perform(const AccessRequest& request) {
    Widget* w = find_access(request.target);
    if (w == nullptr || !w->enabled() || !w->visible()) {
        return false;
    }
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].options.modal && layer_of(w) < static_cast<std::ptrdiff_t>(i)) {
            return false;
        }
    }
    const bool done = w->on_access_action(ctx_, request);
    free_closed();
    return done;
}

/// Gives the text input state of the focused widget.
TextInputState Root::text_input() {
    TextInputState s;
    s.resets = composition_resets_;
    if (focused_ != nullptr && focused_->takes_text() && focused_->enabled()) {
        s.active = true;
        s.owner = focused_;
        s.caret = focused_->caret_rect(ctx_);
    }
    return s;
}

/// Moves the focus to the next focusable widget, or to the previous one when backward is true.
void Root::focus_next(bool backward) {
    // Tab stays in the layer of the focus: the content or one popup. A modal popup keeps the focus in it.
    std::ptrdiff_t layer = focused_ != nullptr ? layer_of(focused_) : -1;
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].options.modal && static_cast<std::ptrdiff_t>(i) > layer) {
            layer = static_cast<std::ptrdiff_t>(i);
        }
    }
    std::vector<Widget*> order;
    Widget* scope = layer >= 0 ? popups_[static_cast<std::size_t>(layer)].widget.get() : content_.get();
    if (scope != nullptr) {
        collect_focusable(scope, order);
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

// --- Popups -------------------------------------------------------------------------

/// Adds a popup on top, puts it next to its anchor and moves the focus into it. An open tooltip closes first.
void Root::add_popup(std::unique_ptr<Widget> popup, PopupOptions options) {
    close_tooltip();
    popup->parent_ = nullptr;
    popup->attach(this);
    const bool takes_focus = options.takes_focus;
    popups_.push_back(Popup{std::move(popup), std::move(options), focused_, false});
    if (ctx_.needs_layout()) {
        layout(size_);
    } else {
        place_popup(popups_.back());
    }
    if (takes_focus) {
        std::vector<Widget*> order;
        collect_focusable(popups_.back().widget.get(), order);
        set_focus(order.empty() ? nullptr : order.front(), false);
    }
    ctx_.invalidate();
}

/// Puts a popup next to its anchor. A popup that does not fit on its side goes to the other side, and then moves
/// into the window.
void Root::place_popup(Popup& p) {
    Size s = p.widget->measure(ctx_, size_);
    s.width = std::min(std::ceil(s.width), size_.width);
    s.height = std::min(std::ceil(s.height), size_.height);
    const Rect& a = p.options.anchor;
    const float gap = p.options.gap;
    float x = a.x;
    float y = a.bottom() + gap;
    switch (p.options.placement) {
        case Placement::below:
        case Placement::below_end:
            if (p.options.placement == Placement::below_end) {
                x = a.right() - s.width;
            }
            if (y + s.height > size_.height && a.y - gap - s.height >= 0) {
                y = a.y - gap - s.height;
            }
            break;
        case Placement::above:
            y = a.y - gap - s.height;
            if (y < 0 && a.bottom() + gap + s.height <= size_.height) {
                y = a.bottom() + gap;
            }
            break;
        case Placement::right:
            x = a.right() + gap;
            y = a.y;
            if (x + s.width > size_.width && a.x - gap - s.width >= 0) {
                x = a.x - gap - s.width;
            }
            break;
        case Placement::center:
            x = (size_.width - s.width) / 2;
            y = (size_.height - s.height) / 2;
            break;
    }
    x = std::round(std::clamp(x, 0.0f, std::max(0.0f, size_.width - s.width)));
    y = std::round(std::clamp(y, 0.0f, std::max(0.0f, size_.height - s.height)));
    p.widget->arrange(ctx_, Rect{x, y, s.width, s.height});
}

/// Gives the index of the open popup that holds a widget, or -1.
std::ptrdiff_t Root::layer_of(const Widget* widget) const noexcept {
    if (widget == nullptr) {
        return -1;
    }
    while (widget->parent() != nullptr) {
        widget = widget->parent();
    }
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].widget.get() == widget) {
            return static_cast<std::ptrdiff_t>(i);
        }
    }
    return -1;
}

/// Tells if a widget is an open popup or is in one.
bool Root::in_popup(const Widget* widget) const noexcept {
    return layer_of(widget) >= 0;
}

/// Gives the widget under a point. Tooltips take no input, and a modal popup hides the layers below it.
Widget* Root::hit(Point p, std::ptrdiff_t& layer) const noexcept {
    for (std::size_t i = popups_.size(); i-- > 0;) {
        const Popup& popup = popups_[i];
        if (popup.tooltip) {
            continue;
        }
        layer = static_cast<std::ptrdiff_t>(i);
        if (Widget* w = popup.widget->hit_test(p)) {
            return w;
        }
        if (popup.options.modal) {
            return nullptr;
        }
    }
    layer = -1;
    return content_ ? content_->hit_test(p) : nullptr;
}

/// Changes the widget that a drag of files is over, and its flag. Asks for a repaint when it changes.
void Root::set_drop_target(Widget* widget) noexcept {
    if (widget == drop_target_) {
        return;
    }
    if (drop_target_ != nullptr) {
        drop_target_->drop_hovered_ = false;
    }
    drop_target_ = widget;
    if (widget != nullptr) {
        widget->drop_hovered_ = true;
    }
    ctx_.invalidate();
}

/// Sends a drag of files to the nearest widget under the position that takes dropped files.
bool Root::dispatch(const FileDropEvent& event) {
    free_closed();
    if (event.phase == DropPhase::leave) {
        set_drop_target(nullptr);
        return false;
    }
    std::ptrdiff_t layer = -1;
    Widget* target = hit(event.position, layer);
    while (target != nullptr && (!target->accepts_drop() || !target->enabled())) {
        target = target->parent();
    }
    if (event.phase != DropPhase::drop) {
        set_drop_target(target);
        return target != nullptr;
    }
    set_drop_target(nullptr);
    if (target == nullptr) {
        return false;
    }
    const auto fn = target->drop_files_;  // A copy: the function can free the widget.
    fn(ctx_, event.files);
    return true;
}

/// Closes a popup and all popups above it.
void Root::close_popup(Widget* popup) {
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].widget.get() == popup) {
            close_from(i);
            return;
        }
    }
}

/// Closes all popups.
void Root::close_popups() {
    if (!popups_.empty()) {
        close_from(0);
    }
}

/// Closes the popups from an index up to the top. The widgets stay attached until free_closed, so that a widget
/// that is freed before then still tells Root to forget it. The close functions run last, from the top popup down,
/// so that they can open new popups.
void Root::close_from(std::size_t index) {
    if (index >= popups_.size()) {
        return;
    }
    std::vector<Popup> closing;
    for (std::size_t i = index; i < popups_.size(); ++i) {
        closing.push_back(std::move(popups_[i]));
    }
    popups_.erase(popups_.begin() + static_cast<std::ptrdiff_t>(index), popups_.end());

    /// Tells if a widget is in one of the closing popups.
    const auto closing_has = [&closing](const Widget* w) {
        if (w == nullptr) {
            return false;
        }
        while (w->parent() != nullptr) {
            w = w->parent();
        }
        return std::any_of(closing.begin(), closing.end(), [w](const Popup& p) { return p.widget.get() == w; });
    };
    if (closing_has(captured_)) {
        captured_->pressed_ = false;
        captured_ = nullptr;
    }
    if (closing_has(hovered_)) {
        set_hovered(nullptr);
    }
    if (closing_has(focused_)) {
        Widget* back = closing.front().restore_focus;
        if (closing_has(back)) {
            back = nullptr;
        }
        const bool keyboard = focus_visible_;
        set_focus(back, keyboard && back != nullptr);
    }
    std::vector<std::function<void()>> callbacks;
    for (auto it = closing.rbegin(); it != closing.rend(); ++it) {
        if (it->options.on_close) {
            callbacks.push_back(std::move(it->options.on_close));
        }
        closed_.push_back(std::move(it->widget));
    }
    ctx_.invalidate();
    for (auto& fn : callbacks) {
        fn();
    }
}

/// Frees the popups that closed during the last event.
void Root::free_closed() noexcept {
    // A destructor can close more popups, so take the list first.
    while (!closed_.empty()) {
        std::vector<std::unique_ptr<Widget>> list = std::move(closed_);
        closed_.clear();
        list.clear();
    }
}

/// Closes the tooltip, when one shows.
void Root::close_tooltip() {
    if (!popups_.empty() && popups_.back().tooltip) {
        close_from(popups_.size() - 1);
    }
}

/// Gives the nearest widget from the hovered widget up that has a tooltip.
Widget* Root::tooltip_owner() const noexcept {
    for (Widget* w = hovered_; w != nullptr; w = w->parent()) {
        if (!w->tooltip().empty()) {
            return w;
        }
    }
    return nullptr;
}

/// Starts the tooltip timer when the pointer moves to a widget with another tooltip, and closes the old tooltip.
void Root::update_tooltip() {
    Widget* owner = tooltip_owner();
    if (owner == tooltip_for_) {
        return;
    }
    close_tooltip();
    tooltip_for_ = owner;
    tooltip_since_ = -1;  // tick starts the time, because the clock of the context moves only in tick.
    if (owner != nullptr) {
        ctx_.request_tick_at(0);
    }
}

}  // namespace dc::ui
