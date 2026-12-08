// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/value.hpp>

#include <algorithm>
#include <cmath>

#include <deckcast/ui/label.hpp>

namespace dc::ui {

// --- ValueControl -----------------------------------------------------------------------

/// Sets the value, clamped to 0 to 1, without a call to the change function.
void ValueControl::set_value(float value) noexcept {
    value_ = std::clamp(value, 0.0f, 1.0f);
}

/// Sets the value that a double click gives.
void ValueControl::set_default(float value) noexcept {
    default_ = std::clamp(value, 0.0f, 1.0f);
}

/// Gives the value in percent for screen readers.
std::string ValueControl::accessible_value() const {
    return std::to_string(static_cast<int>(std::lround(value_ * 100.0f))) + "%";
}

/// Sets the value from user input and calls the change function when it changed.
void ValueControl::change(Context& ctx, float value) {
    const float old = value_;
    set_value(value);
    if (value_ != old) {
        ctx.invalidate();
        if (on_change_) {
            on_change_(value_);
        }
    }
}

/// Changes the value with the keyboard.
bool ValueControl::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    const float step = (e.modifiers & mod_shift) != 0 ? step_ / 10 : step_;
    switch (e.key) {
        case Key::up:
        case Key::right: change(ctx, value_ + step); return true;
        case Key::down:
        case Key::left: change(ctx, value_ - step); return true;
        case Key::page_up: change(ctx, value_ + step_ * 10); return true;
        case Key::page_down: change(ctx, value_ - step_ * 10); return true;
        case Key::home: change(ctx, 0); return true;
        case Key::end: change(ctx, 1); return true;
        default: return false;
    }
}

/// Sets the default value on a double click.
bool ValueControl::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type == PointerType::down && e.button == PointerButton::left && e.clicks == 2) {
        change(ctx, default_);
        return true;
    }
    return false;
}

// --- Slider -----------------------------------------------------------------------------

namespace {
constexpr float kThumb = 18;  ///< Diameter of the slider thumb.
}  // namespace

/// Makes a slider with a start value.
Slider::Slider(float value) {
    set_value(value);
}

/// Gives a height of 18 pixels and a width of 160 pixels, or the available width.
Size Slider::measure_content(Context&, Size available) {
    return {available.width > 0 ? std::min(available.width, 160.0f) : 160.0f, kThumb};
}

/// Moves the thumb to the pointer while the button is down.
bool Slider::on_pointer(Context& ctx, const PointerEvent& e) {
    if (ValueControl::on_pointer(ctx, e)) {
        return true;
    }
    const bool drag = e.type == PointerType::down || (e.type == PointerType::move && pressed());
    if (drag) {
        const Rect b = bounds();
        const float travel = std::max(1.0f, b.width - kThumb);
        change(ctx, (e.position.x - b.x - kThumb / 2) / travel);
        return true;
    }
    return e.type == PointerType::up;
}

/// Paints the track, the fill and the thumb.
void Slider::paint(Painter& p, Context& ctx) const {
    const Palette& c = ctx.theme().colors;
    const Rect b = bounds();
    const float cy = b.y + b.height / 2;
    const float x = b.x + kThumb / 2 + value() * (b.width - kThumb);
    const Color accent = enabled() ? c.accent : c.line_strong;
    p.fill_rect({b.x, cy - 2, b.width, 4}, c.control, 2);
    p.fill_rect({b.x, cy - 2, x - b.x, 4}, accent, 2);
    p.fill_circle({x, cy}, kThumb / 2, accent);
    p.fill_circle({x, cy}, kThumb / 2 - 3, enabled() ? c.text : c.text_disabled);
}

// --- Knob -------------------------------------------------------------------------------

namespace {
constexpr float kKnobStart = 135;  ///< Angle of value 0, in degrees: bottom left.
constexpr float kKnobSweep = 270;  ///< Angle from value 0 to value 1.
}  // namespace

/// Makes a knob with a start value and a diameter.
Knob::Knob(float value, float diameter) : diameter_(diameter) {
    set_value(value);
    set_default(0.5f);
}

/// Gives the square size.
Size Knob::measure_content(Context&, Size) {
    return {diameter_, diameter_};
}

/// Turns the knob with a vertical drag.
bool Knob::on_pointer(Context& ctx, const PointerEvent& e) {
    if (ValueControl::on_pointer(ctx, e)) {
        return true;
    }
    if (e.type == PointerType::down) {
        drag_start_y_ = e.position.y;
        drag_start_value_ = value();
        return true;
    }
    if (e.type == PointerType::move && pressed()) {
        const float range = (e.modifiers & mod_shift) != 0 ? 2000.0f : 200.0f;
        change(ctx, drag_start_value_ + (drag_start_y_ - e.position.y) / range);
        return true;
    }
    if (e.type == PointerType::wheel) {
        change(ctx, value() - e.wheel.y * 0.02f);
        return true;
    }
    return e.type == PointerType::up;
}

/// Paints the track arc, the value arc, the body and the pointer line.
void Knob::paint(Painter& p, Context& ctx) const {
    const Palette& c = ctx.theme().colors;
    const Rect b = bounds();
    const float k = std::min(b.width, b.height) / 76.0f;
    const Point center = b.center();
    const Color accent = enabled() ? c.accent : c.line_strong;
    p.stroke_arc(center, 33 * k, kKnobStart, kKnobSweep, Stroke{c.line, 4 * k, LineCap::round});
    const float from = bipolar() ? default_value() : 0.0f;
    const float sweep = (value() - from) * kKnobSweep;
    if (std::abs(sweep) > 0.01f) {
        p.stroke_arc(center, 33 * k, kKnobStart + from * kKnobSweep, sweep, Stroke{accent, 4 * k, LineCap::round});
    }
    p.fill_circle(center, 26 * k, c.control);
    p.stroke_circle(center, 26 * k, Stroke{hovered() ? c.text_muted : c.line_strong, 1.5f * k});
    constexpr float kDeg = 3.14159265f / 180.0f;
    const float a = (kKnobStart + value() * kKnobSweep) * kDeg;
    const Point tip{center.x + 20 * k * std::cos(a), center.y + 20 * k * std::sin(a)};
    p.stroke_line(center, tip, Stroke{enabled() ? c.text : c.text_disabled, 3 * k, LineCap::round});
}

// --- Fader ------------------------------------------------------------------------------

namespace {
constexpr float kCapW = 30;    ///< Width of a vertical fader cap.
constexpr float kCapH = 22;    ///< Height of a vertical fader cap.
constexpr float kXCap = 30;    ///< Side of the crossfader cap.
constexpr float kFaderW = 34;  ///< Width of a vertical fader.
constexpr float kMarkGap = 6;  ///< Space between the track of a vertical fader and its marks.
}  // namespace

/// Makes a fader of a kind with a start value.
Fader::Fader(FaderKind kind, float value, float length) : kind_(kind), length_(length) {
    set_value(value);
    if (kind != FaderKind::channel) {
        set_default(0.5f);
        set_bipolar(kind == FaderKind::tempo);
    }
}

/// Gives 34 × length for vertical faders, plus the width of the marks, and length × 30 for the crossfader.
Size Fader::measure_content(Context& ctx, Size) {
    if (!vertical()) {
        return {length_, kXCap};
    }
    float marks = 0;
    const TextStyle style = Label::style_for(TextRole::small, ctx.theme());
    for (const std::string& m : marks_) {
        marks = std::max(marks, kMarkGap + ctx.font().shape(m, style).width);
    }
    return {kFaderW + marks, length_};
}

/// Gives the value for a cap center at a point.
float Fader::value_at(Point p) const noexcept {
    const Rect b = bounds();
    if (vertical()) {
        const float travel = std::max(1.0f, b.height - kCapH);
        return 1.0f - (p.y - b.y - kCapH / 2) / travel;
    }
    const float travel = std::max(1.0f, b.width - kXCap);
    return (p.x - b.x - kXCap / 2) / travel;
}

/// Moves the cap with the pointer while the button is down.
bool Fader::on_pointer(Context& ctx, const PointerEvent& e) {
    if (ValueControl::on_pointer(ctx, e)) {
        return true;
    }
    const Rect b = bounds();
    if (e.type == PointerType::down) {
        // On the cap, keep the grab point. On the track, the cap jumps to the pointer.
        const float travel = vertical() ? b.height - kCapH : b.width - kXCap;
        const float cap_center =
            vertical() ? b.y + kCapH / 2 + (1 - value()) * travel : b.x + kXCap / 2 + value() * travel;
        const float pos = vertical() ? e.position.y : e.position.x;
        const float half = (vertical() ? kCapH : kXCap) / 2;
        grab_offset_ = std::abs(pos - cap_center) <= half ? pos - cap_center : 0.0f;
        change(ctx, value_at(vertical() ? Point{e.position.x, pos - grab_offset_}
                                        : Point{pos - grab_offset_, e.position.y}));
        return true;
    }
    if (e.type == PointerType::move && pressed()) {
        const Point p = vertical() ? Point{e.position.x, e.position.y - grab_offset_}
                                   : Point{e.position.x - grab_offset_, e.position.y};
        const float target = value_at(p);
        // Shift moves the cap at a tenth of the speed, for fine tempo changes.
        change(ctx, (e.modifiers & mod_shift) != 0 ? value() + (target - value()) * 0.1f : target);
        return true;
    }
    if (e.type == PointerType::wheel) {
        change(ctx, value() - e.wheel.y * 0.02f);
        return true;
    }
    return e.type == PointerType::up;
}

/// Paints the track, the fill and the cap.
void Fader::paint(Painter& p, Context& ctx) const {
    const Palette& c = ctx.theme().colors;
    // With marks, the track is at the left and the marks fill the rest of the width.
    const Rect b = vertical() && !marks_.empty() ? Rect{bounds().x, bounds().y, kFaderW, bounds().height} : bounds();
    const Color accent = enabled() ? c.accent : c.line_strong;
    const Color mark = enabled() ? c.text : c.text_disabled;
    const Color cap_line = hovered() || pressed() ? c.text_muted : c.cap_line;
    if (vertical()) {
        const float tx = b.x + (b.width - 4) / 2;
        const float travel = b.height - kCapH;
        const float cap_y = b.y + (1 - value()) * travel;
        const float cap_mid = cap_y + kCapH / 2;
        p.fill_rect({tx, b.y, 4, b.height}, c.control, 2);
        if (bipolar()) {
            const float mid = b.y + kCapH / 2 + (1 - default_value()) * travel;
            p.fill_rect({tx, std::min(mid, cap_mid), 4, std::abs(mid - cap_mid)}, accent, 2);
        } else {
            p.fill_rect({tx, cap_mid, 4, b.bottom() - cap_mid}, accent, 2);
        }
        const Rect cap{b.x + (b.width - kCapW) / 2, cap_y, kCapW, kCapH};
        p.fill_rect(cap, c.cap, 4);
        p.stroke_rect(cap, Stroke{cap_line, 1}, 4);
        p.fill_rect({cap.x + 4, cap.y + 9, kCapW - 8, 2}, mark);
        paint_marks(p, ctx, b);
    } else {
        const float ty = b.y + (b.height - 4) / 2;
        p.fill_rect({b.x, ty, b.width, 4}, c.control, 2);
        p.fill_rect({b.x + b.width / 2 - 0.5f, b.y + 6, 1, b.height - 12}, c.line_strong);
        const float cap_x = b.x + value() * (b.width - kXCap);
        const Rect cap{cap_x, b.y + (b.height - kXCap) / 2, kXCap, kXCap};
        p.fill_rect(cap, c.cap, 4);
        p.stroke_rect(cap, Stroke{cap_line, 1}, 4);
        p.fill_rect({cap.x + kXCap / 2 - 1, cap.y + 4, 2, kXCap - 8}, mark);
    }
}

/// Paints the scale marks on the right of the track: the first mark at the top of the travel, the last at the bottom.
void Fader::paint_marks(Painter& p, Context& ctx, const Rect& track) const {
    if (marks_.empty()) {
        return;
    }
    const Theme& t = ctx.theme();
    const TextStyle style = Label::style_for(TextRole::small, t);
    const float travel = track.height - kCapH;
    const auto n = static_cast<float>(marks_.size());
    for (std::size_t i = 0; i < marks_.size(); ++i) {
        const float f = n > 1 ? static_cast<float>(i) / (n - 1) : 0.5f;
        const float y = track.y + kCapH / 2 + f * travel;
        const TextRun& run = ctx.font().shape(marks_[i], style);
        p.draw_text(run, {track.right() + kMarkGap, y + (run.ascent - run.descent) / 2},
                    enabled() ? t.colors.text_muted : t.colors.text_disabled);
    }
}

/// Adds the number: the value from 0 to 1 with the key step.
void ValueControl::describe(AccessNode& node) const {
    Widget::describe(node);
    node.number = AccessNumber{value_, 0.0, 1.0, step_};
}

/// Sets the value from assistive technology as a change by the user.
bool ValueControl::on_access_action(Context& ctx, const AccessRequest& request) {
    if (request.action == AccessAction::set_value) {
        change(ctx, static_cast<float>(request.value));
        return true;
    }
    return Widget::on_access_action(ctx, request);
}

}  // namespace dc::ui
