// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/button.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>

#include "draw_util.hpp"

namespace dc::ui {

// --- Pressable --------------------------------------------------------------------------

/// Does the action of the widget. The default calls the click function.
void Pressable::activate(Context& ctx) {
    ctx.invalidate();
    if (on_click_) {
        on_click_();
    }
}

/// Clicks when the left button goes up over the widget after it went down on it.
bool Pressable::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.button != PointerButton::left) {
        return false;
    }
    if (e.type == PointerType::down) {
        ctx.invalidate();
        return true;
    }
    if (e.type == PointerType::up) {
        if (pressed() && bounds().contains(e.position)) {
            activate(ctx);
        }
        ctx.invalidate();
        return true;
    }
    return false;
}

/// Clicks on Space or Enter.
bool Pressable::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type == KeyType::down && (e.key == Key::space || e.key == Key::enter)) {
        activate(ctx);
        return true;
    }
    return false;
}

// --- Button -----------------------------------------------------------------------------

namespace {

/// Gives the text style of a button label.
TextStyle button_style(const Theme& t, bool bold) noexcept {
    return {t.metrics.body_size, bold ? 700.0f : 400.0f};
}

/// Gives a color a little nearer to another color, for hover and press feedback.
Color toward(Color c, Color target, f32 amount) noexcept {
    return Color::mix(c, target, amount);
}

}  // namespace

/// Makes a button with a text and a look.
Button::Button(std::string text, ButtonKind kind) : text_(std::move(text)), kind_(kind) {}

/// Changes the text.
void Button::set_text(std::string text) {
    text_ = std::move(text);
}

/// Gives the text width plus padding, and the control height.
Size Button::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    // Measure with the bold style so that a toggle does not change width when it lights.
    const TextRun& run = ctx.font().shape(text_, button_style(t, true));
    return {run.width + 2 * t.metrics.padding_x, t.metrics.control_height};
}

/// Paints a button face.
void Button::paint_face(Painter& p, Context& ctx, bool lit) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const f32 r = t.metrics.radius;
    const Rect b = bounds();
    const bool primary = kind_ == ButtonKind::primary && !lit;
    Color fill = primary ? c.accent : c.control;
    Color border = primary ? c.accent : (lit ? c.accent : c.line_strong);
    Color text = primary ? c.on_accent : (lit ? c.accent : c.text);
    bool bold = primary || lit;
    f32 border_w = lit ? 2.0f : t.metrics.border;
    f32 dash = 0;

    if (!enabled()) {
        fill = c.surface;
        border = c.line;
        text = c.text_disabled;
        bold = false;
        border_w = 1;
        dash = 3;
    } else if (pressed()) {
        fill = toward(fill, c.page, 0.25f);
    } else if (hovered()) {
        fill = toward(fill, c.text, 0.06f);
        if (!primary && !lit) {
            border = toward(border, c.text, 0.25f);
        }
    }
    p.fill_rect(b, fill, r);
    p.stroke_rect(b, Stroke{border, border_w, LineCap::butt, dash}, r);
    const TextRun& run = ctx.font().shape(text_, button_style(t, bold));
    p.draw_text(run, {b.x + (b.width - run.width) / 2, detail::baseline_in(b, run)}, text);
}

/// Paints the button.
void Button::paint(Painter& p, Context& ctx) const {
    paint_face(p, ctx, false);
}

// --- ToggleButton -----------------------------------------------------------------------

/// Makes a toggle button with a text and a start state.
ToggleButton::ToggleButton(std::string text, bool on) : Button(std::move(text)), on_(on) {}

/// Changes the state and calls the functions.
void ToggleButton::activate(Context& ctx) {
    on_ = !on_;
    if (on_change_) {
        on_change_(on_);
    }
    Pressable::activate(ctx);
}

/// Paints the button, lit when it is on.
void ToggleButton::paint(Painter& p, Context& ctx) const {
    paint_face(p, ctx, on_);
}

// --- IconButton -------------------------------------------------------------------------

/// Makes an icon button.
IconButton::IconButton(Icon icon, bool primary, f32 size) : icon_(icon), primary_(primary), size_(size) {}

/// Gives the icon name, or the name from set_accessible_name.
std::string IconButton::accessible_name() const {
    std::string name = Widget::accessible_name();
    return name.empty() ? std::string(to_string(icon_)) : name;
}

/// Gives the square size.
Size IconButton::measure_content(Context&, Size) {
    return {size_, size_};
}

/// Paints the button and the icon.
void IconButton::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    Color fill = primary_ ? c.accent : Color{0, 0, 0, 0};
    Color border = primary_ ? c.accent : c.line;
    Color mark = primary_ ? c.on_accent : c.text;
    if (!enabled()) {
        fill = Color{0, 0, 0, 0};
        border = c.line;
        mark = c.text_disabled;
    } else if (pressed()) {
        fill = primary_ ? toward(c.accent, c.page, 0.25f) : c.control;
    } else if (hovered()) {
        fill = primary_ ? toward(c.accent, c.text, 0.06f) : c.control;
    }
    p.fill_rect(b, fill, t.metrics.radius);
    p.stroke_rect(b, Stroke{border, 1}, t.metrics.radius);
    const f32 icon = std::round(b.width * 16.0f / 36.0f);
    draw_icon(p, icon_, {b.x + (b.width - icon) / 2, b.y + (b.height - icon) / 2, icon, icon}, mark);
}

// --- Pad --------------------------------------------------------------------------------

/// Makes a pad with a title, a detail text and an optional color.
Pad::Pad(std::string title, std::string detail, std::optional<Color> color)
    : title_(std::move(title)), detail_(std::move(detail)), color_(color) {}

/// Sets the detail text.
void Pad::set_detail(std::string detail) {
    detail_ = std::move(detail);
}

/// Gives a height of 52 pixels and the width of the longer text.
Size Pad::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    const f32 w1 = ctx.font().shape(title_, {t.metrics.body_size, 700}).width;
    const f32 w2 = ctx.font().shape(detail_, {t.metrics.caption_size, 500, 100, true}).width;
    return {std::max(w1, w2) + 20, 52};
}

/// Paints the pad.
void Pad::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    const std::optional<Color> lit = empty_ ? std::nullopt : accent_ ? std::optional<Color>(c.accent) : color_;
    Color fill = lit ? *lit : c.control;
    Color title = lit ? Color::hex(0x0E0F13) : c.text;
    Color detail = lit ? Color::hex(0x0E0F13) : c.text_muted;
    if (accent_) {
        title = detail = c.on_accent;
    }
    if (!enabled()) {
        fill = c.surface;
        title = detail = c.text_disabled;
    } else if (pressed()) {
        fill = toward(fill, c.page, 0.25f);
    } else if (hovered()) {
        fill = toward(fill, c.text, 0.08f);
    }
    if (empty_) {
        // An empty slot has no fill: only a dashed border, and both texts are muted.
        title = detail = enabled() ? c.text_muted : c.text_disabled;
        if (hovered() || pressed()) {
            p.fill_rect(b, fill.with_alpha(0.5f), 8);
        }
        p.stroke_rect(b, Stroke{c.line_strong, 1, LineCap::butt, 3}, 8);
    } else {
        p.fill_rect(b, fill, 8);
        if (!lit) {
            p.stroke_rect(b, Stroke{c.line_strong, 1}, 8);
        }
    }
    const Rect inner = b.inset(Insets{10, 8, 10, 8});
    const TextRun& t1 = ctx.font().shape(title_, {t.metrics.body_size, 700});
    const TextRun& t2 = ctx.font().shape(detail_, {t.metrics.caption_size, 500, 100, true});
    p.push_clip(b);
    p.draw_text(t1, {inner.x, inner.y + t1.ascent}, title);
    p.draw_text(t2, {inner.x, inner.bottom() - t2.descent}, detail);
    p.pop_clip();
}

}  // namespace dc::ui
