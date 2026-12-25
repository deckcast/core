// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/hour_strip.hpp>

#include <algorithm>

namespace dc::broadcast_ui {

namespace {

constexpr s64 hour_ms = 3'600'000;
constexpr f32 strip_height = 40;
constexpr f32 scale_height = 20;
constexpr f32 gap = 2;          ///< The space between two slots.
constexpr f32 least_text = 44;  ///< A narrower slot has no text.
constexpr f32 text_padding = 5;

}  // namespace

/// The name is for screen readers.
HourStrip::HourStrip() {
    set_accessible_name("The hour");
}

/// Keeps the position inside the strip.
f32 HourStrip::x_of(s64 offset_ms) const noexcept {
    const f64 part = static_cast<f64>(std::clamp<s64>(offset_ms, 0, hour_ms)) / static_cast<f64>(hour_ms);
    return bounds().x + static_cast<f32>(part) * bounds().width;
}

/// A short slot stays visible.
ui::Rect HourStrip::part_rect(usize index) const noexcept {
    const HourPart& part = parts_[index];
    if (part.offset_ms >= hour_ms) {
        return {};
    }
    const f32 left = x_of(part.offset_ms);
    const f32 right = x_of(part.offset_ms + part.length_ms);
    return {left, bounds().y, std::max(2.0F, right - left - gap), strip_height};
}

/// Has a fixed height.
ui::Size HourStrip::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, strip_height + scale_height};
}

/// Uses a tint for the slot, so that the text stays easy to read, and the full color for its bar.
void HourStrip::paint(ui::Painter& painter, ui::Context& ctx) const {
    const ui::Theme& theme = ctx.theme();
    const ui::TextStyle style{theme.metrics.small_size};
    painter.fill_rect({bounds().x, bounds().y, bounds().width, strip_height}, theme.colors.field, theme.metrics.radius);
    for (usize i = 0; i < parts_.size(); ++i) {
        const ui::Rect r = part_rect(i);
        if (r.empty()) {
            continue;
        }
        const ui::Color color = ui::color_of(theme.colors, parts_[i].color);
        painter.fill_rect(r, color.with_alpha(0.28F), 3);
        painter.fill_rect({r.x, r.bottom() - 4, r.width, 4}, color, 2);
        if (parts_[i].hard) {
            painter.fill_rect({r.x, r.y, 2, r.height}, theme.colors.text);
        }
        if (r.width >= least_text) {
            painter.push_clip(r.inset({text_padding, 0, 2, 0}));
            const ui::TextRun& run = ctx.font().shape(parts_[i].text, style);
            painter.draw_text(run, {r.x + text_padding, r.y + (strip_height + run.ascent) / 2 - 3}, theme.colors.text);
            painter.pop_clip();
        }
        if (selected_ == i) {
            painter.stroke_rect(r, {theme.colors.text, 2}, 3);
        }
    }
    const ui::TextStyle numbers{theme.metrics.small_size, 400, 100, true};
    for (int minute = 0; minute <= 60; minute += 15) {
        const ui::TextRun& run = ctx.font().shape((minute == 0 ? ":0" : ":") + std::to_string(minute), numbers);
        const f32 last = std::max(bounds().x, bounds().right() - run.width);
        const f32 x = std::clamp(x_of(minute * 60'000LL) - run.width / 2, bounds().x, last);
        painter.draw_text(run, {x, bounds().y + strip_height + 4 + run.ascent}, theme.colors.text_muted);
    }
}

}  // namespace dc::broadcast_ui
