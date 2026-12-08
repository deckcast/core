// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/choice.hpp>

#include <algorithm>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

constexpr float kBox = 18;     ///< Side of a check box and diameter of a radio button.
constexpr float kBoxGap = 10;  ///< Space between the box and the text.
constexpr float kRowGap = 10;  ///< Space between radio options.

}  // namespace

// --- CheckBox ---------------------------------------------------------------------------

/// Makes a check box with a text and a start state.
CheckBox::CheckBox(std::string text, bool checked) : text_(std::move(text)), checked_(checked) {}

/// Changes the state and calls the functions.
void CheckBox::activate(Context& ctx) {
    checked_ = !checked_;
    if (on_change_) {
        on_change_(checked_);
    }
    Pressable::activate(ctx);
}

/// Gives the box, the gap and the text width.
Size CheckBox::measure_content(Context& ctx, Size) {
    const TextRun& run = ctx.font().shape(text_, {ctx.theme().metrics.body_size});
    return {kBox + kBoxGap + run.width, std::max(kBox, run.height())};
}

/// Paints the box and the text.
void CheckBox::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    const Rect box{b.x, b.y + (b.height - kBox) / 2, kBox, kBox};
    const bool on = enabled();
    if (checked_) {
        p.fill_rect(box, on ? c.accent : c.line_strong, 4);
        draw_icon(p, Icon::check, box.inset(3), on ? c.on_accent : c.surface);
    } else {
        p.fill_rect(box, c.field, 4);
        p.stroke_rect(box, Stroke{hovered() && on ? c.text_muted : c.line_strong, 1.5f}, 4);
    }
    const TextRun& run = ctx.font().shape(text_, {t.metrics.body_size});
    p.draw_text(run, {box.right() + kBoxGap, detail::baseline_in(b, run)}, on ? c.text : c.text_disabled);
}

// --- RadioGroup -------------------------------------------------------------------------

/// Makes a group with options and the index of the selected option.
RadioGroup::RadioGroup(std::vector<std::string> options, int selected) : options_(std::move(options)), selected_(0) {
    set_selected(selected);
}

/// Selects an option without a call to the change function.
void RadioGroup::set_selected(int index) noexcept {
    selected_ = options_.empty() ? -1 : std::clamp(index, 0, static_cast<int>(options_.size()) - 1);
}

/// Selects an option from user input.
void RadioGroup::select(Context& ctx, int index) {
    const int old = selected_;
    set_selected(index);
    ctx.invalidate();
    if (selected_ != old && on_change_) {
        on_change_(selected_);
    }
}

/// Gives the selected option for screen readers.
std::string RadioGroup::accessible_value() const {
    return selected_ >= 0 ? options_[static_cast<std::size_t>(selected_)] : std::string{};
}

/// Gives the height of one option.
float RadioGroup::row_height(const Theme& t) const noexcept {
    return std::max(kBox, t.metrics.body_size * 1.3f);
}

/// Gives the size of the column of options.
Size RadioGroup::measure_content(Context& ctx, Size) {
    float w = 0;
    for (const std::string& o : options_) {
        w = std::max(w, ctx.font().shape(o, {ctx.theme().metrics.body_size}).width);
    }
    const auto n = static_cast<float>(options_.size());
    const float rh = row_height(ctx.theme());
    return {kBox + kBoxGap + w, n * rh + std::max(0.0f, n - 1) * kRowGap};
}

/// Selects the option under the pointer.
bool RadioGroup::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type != PointerType::down || e.button != PointerButton::left) {
        return e.type == PointerType::up;
    }
    const float rh = row_height(ctx.theme());
    const int index = static_cast<int>((e.position.y - bounds().y) / (rh + kRowGap));
    select(ctx, index);
    return true;
}

/// Moves the selection with the arrow keys.
bool RadioGroup::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    switch (e.key) {
        case Key::up:
        case Key::left: select(ctx, selected_ - 1); return true;
        case Key::down:
        case Key::right: select(ctx, selected_ + 1); return true;
        default: return false;
    }
}

/// Paints the options.
void RadioGroup::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const float rh = row_height(t);
    const bool on = enabled();
    for (std::size_t i = 0; i < options_.size(); ++i) {
        const Rect row{bounds().x, bounds().y + static_cast<float>(i) * (rh + kRowGap), bounds().width, rh};
        const Point center{row.x + kBox / 2, row.y + rh / 2};
        const bool sel = static_cast<int>(i) == selected_;
        p.stroke_circle(center, kBox / 2 - 0.75f, Stroke{sel && on ? c.accent : c.line_strong, 1.5f});
        if (sel) {
            p.fill_circle(center, 4, on ? c.accent : c.line_strong);
        }
        const TextRun& run = ctx.font().shape(options_[i], {t.metrics.body_size});
        p.draw_text(run, {row.x + kBox + kBoxGap, detail::baseline_in(row, run)}, on ? c.text : c.text_disabled);
    }
}

// --- SegmentedControl -------------------------------------------------------------------

namespace {
constexpr float kSegPad = 3;      ///< Space between the frame and the segments.
constexpr float kSegGap = 2;      ///< Space between segments.
constexpr float kSegHeight = 30;  ///< Height of a segment.
}  // namespace

/// Makes a control with options and the index of the selected option.
SegmentedControl::SegmentedControl(std::vector<std::string> options, int selected)
    : options_(std::move(options)), selected_(0) {
    set_selected(selected);
}

/// Selects an option without a call to the change function.
void SegmentedControl::set_selected(int index) noexcept {
    selected_ = options_.empty() ? -1 : std::clamp(index, 0, static_cast<int>(options_.size()) - 1);
}

/// Selects an option from user input.
void SegmentedControl::select(Context& ctx, int index) {
    const int old = selected_;
    set_selected(index);
    ctx.invalidate();
    if (selected_ != old && on_change_) {
        on_change_(selected_);
    }
}

/// Gives the selected option for screen readers.
std::string SegmentedControl::accessible_value() const {
    return selected_ >= 0 ? options_[static_cast<std::size_t>(selected_)] : std::string{};
}

/// Gives the rectangle of one segment.
Rect SegmentedControl::segment(int index) const noexcept {
    const Rect inner = bounds().inset(kSegPad + 1);
    const auto n = static_cast<float>(std::max<std::size_t>(1, options_.size()));
    const float w = (inner.width - kSegGap * (n - 1)) / n;
    return {inner.x + static_cast<float>(index) * (w + kSegGap), inner.y, w, inner.height};
}

/// Gives the widest option times the number of options, and a height of 38 pixels.
Size SegmentedControl::measure_content(Context& ctx, Size) {
    float w = 0;
    for (const std::string& o : options_) {
        w = std::max(w, ctx.font().shape(o, {ctx.theme().metrics.caption_size, 700}).width + 24);
    }
    const auto n = static_cast<float>(options_.size());
    return {n * w + std::max(0.0f, n - 1) * kSegGap + 2 * (kSegPad + 1), kSegHeight + 2 * (kSegPad + 1)};
}

/// Selects the option under the pointer.
bool SegmentedControl::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type != PointerType::down || e.button != PointerButton::left) {
        return e.type == PointerType::up;
    }
    for (int i = 0; i < static_cast<int>(options_.size()); ++i) {
        const Rect s = segment(i);
        if (e.position.x >= s.x && e.position.x < s.right() + kSegGap) {
            select(ctx, i);
            break;
        }
    }
    return true;
}

/// Moves the selection with the left and right arrow keys.
bool SegmentedControl::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    if (e.key == Key::left) {
        select(ctx, selected_ - 1);
        return true;
    }
    if (e.key == Key::right) {
        select(ctx, selected_ + 1);
        return true;
    }
    return false;
}

/// Paints the frame and the options.
void SegmentedControl::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    p.fill_rect(b, c.field, 7);
    p.stroke_rect(b, Stroke{c.line, 1}, 7);
    const bool on = enabled();
    for (int i = 0; i < static_cast<int>(options_.size()); ++i) {
        const Rect s = segment(i);
        const bool sel = i == selected_;
        if (sel) {
            p.fill_rect(s, on ? c.accent : c.line_strong, 4);
        }
        const TextRun& run =
            ctx.font().shape(options_[static_cast<std::size_t>(i)], {t.metrics.caption_size, sel ? 700.0f : 400.0f});
        const Color color = !on ? c.text_disabled : (sel ? c.on_accent : c.text);
        p.draw_text(run, {s.x + (s.width - run.width) / 2, detail::baseline_in(s, run)}, color);
    }
}

}  // namespace dc::ui
