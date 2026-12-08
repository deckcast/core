// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/containers.hpp>

#include <deckcast/ui/button.hpp>
#include <deckcast/ui/path.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

/// Gives the background of panels and notices: a little lighter than a card in dark mode.
Color inset_fill(const Theme& t) noexcept {
    return Color::mix(t.colors.surface, t.colors.control, 0.5f);
}

/// A thin vertical line between groups of tools.
class ToolbarSeparator : public Widget {
public:
    /// Makes a separator of 1 × 20 logical pixels, with space on each side.
    ToolbarSeparator() { set_fixed_size({9, 20}); }

protected:
    /// Paints the line in the middle.
    void paint(Painter& painter, Context& ctx) const override {
        const Rect& b = bounds();
        const float x = std::round(b.center().x) + 0.5f;
        painter.stroke_line({x, b.y}, {x, b.bottom()}, Stroke{ctx.theme().colors.line, 1});
    }
};

/// The button with three dots in the title bar of a panel. It opens the menu of the panel.
class PanelMenuButton : public Pressable {
public:
    /// Makes the button with the items of the menu.
    explicit PanelMenuButton(std::vector<MenuItem> items) : items_(std::move(items)) {
        set_fixed_size({28, 24});
        set_accessible_name("More");
    }

    /// Frees the button and closes its menu.
    ~PanelMenuButton() override {
        if (menu_ != nullptr && root() != nullptr) {
            root()->close_popup(menu_);
        }
    }
    PanelMenuButton(const PanelMenuButton&) = delete;
    PanelMenuButton& operator=(const PanelMenuButton&) = delete;

    /// Gives Role::button.
    [[nodiscard]] Role role() const noexcept override { return Role::button; }

protected:
    /// Opens the menu below the button, with the right edges in line.
    void activate(Context& ctx) override {
        if (menu_ != nullptr) {
            return;
        }
        PopupOptions options;
        options.anchor = bounds();
        options.placement = Placement::below_end;
        options.on_close = [this] { menu_ = nullptr; };
        menu_ = &Menu::open(ctx, items_, std::move(options));
        ctx.invalidate();
    }

    /// Paints three dots, on a lit back when the pointer is on the button or the menu is open.
    void paint(Painter& painter, Context& ctx) const override {
        const Theme& t = ctx.theme();
        const Rect& b = bounds();
        if (hovered() || menu_ != nullptr) {
            painter.fill_rect(b, t.colors.line, 5);
        }
        const Point c = b.center();
        for (int i = -1; i <= 1; ++i) {
            painter.fill_circle({c.x + static_cast<float>(i) * 5.0f, c.y}, 1.6f, t.colors.text_muted);
        }
    }

private:
    std::vector<MenuItem> items_;
    Menu* menu_{nullptr};
};

constexpr float panel_pad = 12;    ///< Space on the left of the panel title and around the body.
constexpr float group_pad = 14;    ///< Space between the group box frame and its body.
constexpr float group_radius = 6;  ///< Corner radius of the group box frame.
constexpr float notice_bar = 4;    ///< Width of the colored bar of a notice.

}  // namespace

// --- Toolbar ----------------------------------------------------------------------------

/// Makes an empty toolbar: a row with small gaps and padding, centered across.
Toolbar::Toolbar() : Stack(Axis::horizontal, 6) {
    set_padding(Insets::symmetric(8, 7));
    set_align(Align::center);
}

/// Adds a thin vertical line between groups of tools.
void Toolbar::add_separator() {
    emplace<ToolbarSeparator>();
}

/// Paints the line at the bottom.
void Toolbar::paint(Painter& painter, Context& ctx) const {
    const Rect& b = bounds();
    const float y = b.bottom() - 0.5f;
    painter.stroke_line({b.x, y}, {b.right(), y}, Stroke{ctx.theme().colors.line, 1});
}

// --- StatusBar --------------------------------------------------------------------------

/// Makes a status bar with the left and the right text.
StatusBar::StatusBar(std::string left, std::string right) : left_(std::move(left)), right_(std::move(right)) {}

/// Changes the text on the left.
void StatusBar::set_left(std::string text) {
    left_ = std::move(text);
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Changes the text on the right.
void StatusBar::set_right(std::string text) {
    right_ = std::move(text);
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Gives the two texts, with a comma between them.
std::string StatusBar::accessible_name() const {
    if (left_.empty() || right_.empty()) {
        return left_ + right_;
    }
    return left_ + ", " + right_;
}

/// Gives the width of the two texts and the bar height.
Size StatusBar::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    const TextStyle style{t.metrics.caption_size, 400};
    const float w = ctx.font().shape(left_, style).width + ctx.font().shape(right_, style).width + 24 + 24;
    return {std::ceil(w), std::round(t.metrics.caption_size * 1.2f + 14)};
}

/// Paints the line at the top, the left text and the right text. The left text gives way to the right text.
void StatusBar::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    painter.stroke_line({b.x, b.y + 0.5f}, {b.right(), b.y + 0.5f}, Stroke{t.colors.line, 1});
    const TextStyle style{t.metrics.caption_size, 400};
    const TextRun& right = ctx.font().shape(right_, style);
    const float right_w = right.width;
    painter.draw_text(right, {b.right() - 12 - right_w, detail::baseline_in(b, right)}, t.colors.text_muted);
    const TextRun& left = detail::shape_fitted(ctx.font(), left_, style, std::max(0.0f, b.width - 24 - right_w - 24));
    painter.draw_text(left, {b.x + 12, detail::baseline_in(b, left)}, t.colors.text_muted);
}

// --- Panel ------------------------------------------------------------------------------

/// Makes a panel with a title.
Panel::Panel(std::string title) : title_(std::move(title)) {}

/// Gives the height of the title bar.
float Panel::bar_height(const Theme& t) noexcept {
    return std::round(t.metrics.body_size * 1.2f + 20);
}

/// Replaces the body widget. The menu button stays.
void Panel::set_body_widget(std::unique_ptr<Widget> body) {
    if (body_ != nullptr) {
        (void)remove_child(body_);
    }
    body_ = &add(std::move(body));
}

/// Sets the items of the menu button.
void Panel::set_menu(std::vector<MenuItem> items) {
    if (menu_button_ != nullptr) {
        (void)remove_child(menu_button_);  // The button closes its menu when it is freed.
        menu_button_ = nullptr;
    }
    if (!items.empty()) {
        menu_button_ = &emplace<PanelMenuButton>(std::move(items));
    }
}

/// Gives the size of the title bar and the body.
Size Panel::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    const float bar = bar_height(t);
    const float title_w = ctx.font().shape(title_, TextStyle{t.metrics.body_size, 700}).width + 2 * panel_pad + 32;
    Size body{};
    if (body_ != nullptr) {
        body = body_->measure(ctx, {std::max(0.0f, available.width - 2 * panel_pad),
                                    std::max(0.0f, available.height - bar - 2 * panel_pad)});
    }
    return {std::ceil(std::max(title_w, body.width + 2 * panel_pad)), bar + body.height + 2 * panel_pad};
}

/// Puts the body below the title bar, and the menu button at the right of the title bar.
void Panel::arrange_content(Context& ctx) {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const float bar = bar_height(t);
    if (body_ != nullptr) {
        body_->arrange(ctx, Rect{b.x + panel_pad, b.y + bar + panel_pad, b.width - 2 * panel_pad,
                                 std::max(0.0f, b.height - bar - 2 * panel_pad)});
    }
    if (menu_button_ != nullptr) {
        const Size s = menu_button_->fixed_size();
        menu_button_->arrange(ctx,
                              Rect{b.right() - 8 - s.width, b.y + std::round((bar - s.height) / 2), s.width, s.height});
    }
}

/// Paints the frame, the title bar with its bottom line, and the title.
void Panel::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const float radius = 8;
    painter.fill_rect(b, inset_fill(t), radius);
    painter.stroke_rect(b.inset(0.5f), Stroke{t.colors.line_strong, 1}, radius);
    const float bar = bar_height(t);
    painter.stroke_line({b.x + 1, b.y + bar - 0.5f}, {b.right() - 1, b.y + bar - 0.5f}, Stroke{t.colors.line, 1});
    const TextStyle style{t.metrics.body_size, 700};
    const float room = b.width - 2 * panel_pad - (menu_button_ != nullptr ? 32 : 0);
    const TextRun& run = detail::shape_fitted(ctx.font(), title_, style, std::max(0.0f, room));
    painter.draw_text(run, {b.x + panel_pad, detail::baseline_in(Rect{b.x, b.y, b.width, bar}, run)}, t.colors.text);
}

// --- GroupBox ---------------------------------------------------------------------------

/// Makes a group box with a legend.
GroupBox::GroupBox(std::string legend) : legend_(std::move(legend)) {}

/// Gives the size of the body plus the frame and the legend.
Size GroupBox::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    const TextRun& run = ctx.font().shape(legend_, TextStyle{t.metrics.caption_size, 400});
    const float top = std::round(run.height() / 2) + group_pad + std::round(run.height() / 2);
    const float legend_w = run.width + 2 * group_pad + 8;
    const Size inner{std::max(0.0f, available.width - 2 * group_pad),
                     std::max(0.0f, available.height - top - group_pad)};
    const Size body = Widget::measure_content(ctx, inner);
    return {std::ceil(std::max(legend_w, body.width + 2 * group_pad)), top + body.height + group_pad};
}

/// Puts the body inside the frame, below the legend.
void GroupBox::arrange_content(Context& ctx) {
    const Theme& t = ctx.theme();
    const TextRun& run = ctx.font().shape(legend_, TextStyle{t.metrics.caption_size, 400});
    const float top = std::round(run.height() / 2) + group_pad + std::round(run.height() / 2);
    const Rect& b = bounds();
    const Rect area{b.x + group_pad, b.y + top, std::max(0.0f, b.width - 2 * group_pad),
                    std::max(0.0f, b.height - top - group_pad)};
    for (const auto& c : children()) {
        c->arrange(ctx, area);
    }
}

/// Paints the frame with a gap in the top line for the legend, and the legend in the gap.
void GroupBox::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const TextRun& run = ctx.font().shape(legend_, TextStyle{t.metrics.caption_size, 400});
    const Rect& b = bounds();
    const float r = group_radius;
    const float x0 = b.x + 0.5f;
    const float x1 = b.right() - 0.5f;
    const float y0 = b.y + std::round(run.height() / 2) + 0.5f;
    const float y1 = b.bottom() - 0.5f;
    const float gap_start = b.x + group_pad - 6;
    const float gap_end = std::min(x1 - r, b.x + group_pad + run.width + 6);
    Path frame;
    frame.move_to({gap_end, y0})
        .line_to({x1 - r, y0})
        .quad_to({x1, y0}, {x1, y0 + r})
        .line_to({x1, y1 - r})
        .quad_to({x1, y1}, {x1 - r, y1})
        .line_to({x0 + r, y1})
        .quad_to({x0, y1}, {x0, y1 - r})
        .line_to({x0, y0 + r})
        .quad_to({x0, y0}, {x0 + r, y0})
        .line_to({gap_start, y0});
    painter.stroke_path(frame, Stroke{t.colors.line_strong, 1});
    painter.draw_text(run, {b.x + group_pad, b.y + run.ascent}, t.colors.text_muted);
}

// --- Splitter ---------------------------------------------------------------------------

/// Makes a splitter.
Splitter::Splitter(Axis axis) : axis_(axis) {}

/// Puts a pane in its place, in the place of the old pane.
void Splitter::set_pane(std::size_t index, std::unique_ptr<Widget> pane) {
    if (panes_[index] != nullptr) {
        (void)remove_child(panes_[index]);
    }
    panes_[index] = &add(std::move(pane));
}

/// Sets the part of the space that the first pane takes.
void Splitter::set_ratio(float ratio) noexcept {
    ratio_ = std::clamp(ratio, 0.0f, 1.0f);
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Gives the length of the space for the two panes along the axis.
float Splitter::space() const noexcept {
    const float length = axis_ == Axis::horizontal ? bounds().width : bounds().height;
    return std::max(0.0f, length - bar_size);
}

/// Limits a ratio with the minimum pane size.
float Splitter::clamp_ratio(float ratio) const noexcept {
    const float s = space();
    if (s <= 2 * min_pane_) {
        return 0.5f;
    }
    return std::clamp(ratio, min_pane_ / s, 1 - min_pane_ / s);
}

/// Gives the rectangle of the bar.
Rect Splitter::bar() const noexcept {
    const Rect& b = bounds();
    const float first = std::round(clamp_ratio(ratio_) * space());
    return axis_ == Axis::horizontal ? Rect{b.x + first, b.y, bar_size, b.height}
                                     : Rect{b.x, b.y + first, b.width, bar_size};
}

/// Gives the ratio in percent.
std::string Splitter::accessible_value() const {
    return std::to_string(static_cast<int>(std::lround(ratio_ * 100))) + "%";
}

/// Gives the sizes of the panes plus the bar.
Size Splitter::measure_content(Context& ctx, Size available) {
    Size s{};
    for (Widget* p : panes_) {
        if (p == nullptr) {
            continue;
        }
        const Size ps = p->measure(ctx, available);
        if (axis_ == Axis::horizontal) {
            s.width += ps.width;
            s.height = std::max(s.height, ps.height);
        } else {
            s.height += ps.height;
            s.width = std::max(s.width, ps.width);
        }
    }
    if (axis_ == Axis::horizontal) {
        s.width += bar_size;
    } else {
        s.height += bar_size;
    }
    return s;
}

/// Puts the panes on each side of the bar.
void Splitter::arrange_content(Context& ctx) {
    const Rect& b = bounds();
    const Rect r = bar();
    if (axis_ == Axis::horizontal) {
        if (panes_[0] != nullptr) {
            panes_[0]->arrange(ctx, Rect{b.x, b.y, r.x - b.x, b.height});
        }
        if (panes_[1] != nullptr) {
            panes_[1]->arrange(ctx, Rect{r.right(), b.y, b.right() - r.right(), b.height});
        }
    } else {
        if (panes_[0] != nullptr) {
            panes_[0]->arrange(ctx, Rect{b.x, b.y, b.width, r.y - b.y});
        }
        if (panes_[1] != nullptr) {
            panes_[1]->arrange(ctx, Rect{b.x, r.bottom(), b.width, b.bottom() - r.bottom()});
        }
    }
}

/// Paints the bar and its grip. The grip is in the product color.
void Splitter::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect r = bar();
    painter.fill_rect(r, pressed() || hovered() ? t.colors.line : t.colors.control);
    const Point c = r.center();
    const Rect grip = axis_ == Axis::horizontal ? Rect{std::round(c.x) - 1, std::round(c.y) - 14, 2, 28}
                                                : Rect{std::round(c.x) - 14, std::round(c.y) - 1, 28, 2};
    painter.fill_rect(grip, t.colors.accent, 1);
}

/// Takes the points on the bar.
bool Splitter::takes_point(Point p) const noexcept {
    return bar().contains(p);
}

/// Moves the bar so that the first pane has a size, and calls the change function.
void Splitter::move_to(Context& ctx, float first) {
    const float s = space();
    if (s <= 0) {
        return;
    }
    const float next = clamp_ratio(first / s);
    if (next == clamp_ratio(ratio_)) {
        return;
    }
    ratio_ = next;
    ctx.invalidate_layout();
    if (on_change_) {
        on_change_(ratio_);
    }
}

/// Moves the bar with the pointer: a press on the bar takes it, and a move drags it.
bool Splitter::on_pointer(Context& ctx, const PointerEvent& e) {
    const bool h = axis_ == Axis::horizontal;
    const float pos = h ? e.position.x : e.position.y;
    const float start = h ? bounds().x : bounds().y;
    const Rect r = bar();
    if (e.type == PointerType::down && e.button == PointerButton::left && r.contains(e.position)) {
        grab_ = pos - (h ? r.x : r.y);
        ctx.invalidate();
        return true;
    }
    if (e.type == PointerType::move && pressed()) {
        move_to(ctx, pos - grab_ - start);
        return true;
    }
    if (e.type == PointerType::up) {
        ctx.invalidate();
        return true;
    }
    if (e.type == PointerType::move) {
        ctx.invalidate();  // The bar lights when the pointer is on it.
    }
    return false;
}

/// Moves the bar by 10 logical pixels with the arrows of its axis, and to the ends with Home and End.
bool Splitter::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    const bool h = axis_ == Axis::horizontal;
    const float first = std::round(clamp_ratio(ratio_) * space());
    if ((h && e.key == Key::left) || (!h && e.key == Key::up)) {
        move_to(ctx, first - 10);
    } else if ((h && e.key == Key::right) || (!h && e.key == Key::down)) {
        move_to(ctx, first + 10);
    } else if (e.key == Key::home) {
        move_to(ctx, 0);
    } else if (e.key == Key::end) {
        move_to(ctx, space());
    } else {
        return false;
    }
    return true;
}

// --- Notice -----------------------------------------------------------------------------

/// Makes a notice.
Notice::Notice(NoticeKind kind, std::string title, std::string detail)
    : kind_(kind), title_(std::move(title)), detail_(std::move(detail)) {}

/// Changes the texts.
void Notice::set_text(std::string title, std::string detail) {
    title_ = std::move(title);
    detail_ = std::move(detail);
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Gives Role::alert for an error, and Role::status for the other kinds.
Role Notice::role() const noexcept {
    return kind_ == NoticeKind::error ? Role::alert : Role::status;
}

/// Gives the title and the detail.
std::string Notice::accessible_name() const {
    return detail_.empty() ? title_ : title_ + ". " + detail_;
}

/// Gives the size of the texts plus the padding.
Size Notice::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    const TextRun& title = ctx.font().shape(title_, TextStyle{t.metrics.body_size, 700});
    float w = title.width;
    float h = title.height();
    if (!detail_.empty()) {
        const TextRun& detail = ctx.font().shape(detail_, TextStyle{t.metrics.caption_size, 400});
        w = std::max(w, detail.width);
        h += 2 + detail.height();
    }
    return {std::min(available.width, std::ceil(w + notice_bar + 2 * 12)), std::ceil(h + 2 * 11)};
}

/// Paints the box, the colored bar on the left and the texts.
void Notice::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const float radius = 8;
    Color bar = t.colors.accent;
    switch (kind_) {
        case NoticeKind::info: bar = t.colors.accent; break;
        case NoticeKind::success: bar = t.colors.meter_low; break;
        case NoticeKind::warning: bar = t.colors.meter_mid; break;
        case NoticeKind::error: bar = t.colors.meter_high; break;
    }
    painter.fill_rect(b, inset_fill(t), radius);
    painter.push_clip(Rect{b.x, b.y, notice_bar, b.height});
    painter.fill_rect(b, bar, radius);
    painter.pop_clip();
    painter.stroke_rect(b.inset(0.5f), Stroke{t.colors.line, 1}, radius);
    const float x = b.x + notice_bar + 12;
    const float room = std::max(0.0f, b.right() - 12 - x);
    const TextStyle title_style{t.metrics.body_size, 700};
    const TextRun& title = detail::shape_fitted(ctx.font(), title_, title_style, room);
    const float title_h = title.height();
    const float title_ascent = title.ascent;
    float text_h = title_h;
    const TextStyle detail_style{t.metrics.caption_size, 400};
    if (!detail_.empty()) {
        text_h += 2 + ctx.font().shape(detail_, detail_style).height();
    }
    const float top = b.y + std::round((b.height - text_h) / 2);
    painter.draw_text(detail::shape_fitted(ctx.font(), title_, title_style, room), {x, top + title_ascent},
                      t.colors.text);
    if (!detail_.empty()) {
        const TextRun& detail = detail::shape_fitted(ctx.font(), detail_, detail_style, room);
        painter.draw_text(detail, {x, top + title_h + 2 + detail.ascent}, t.colors.text_muted);
    }
}

}  // namespace dc::ui
