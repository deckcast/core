// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/drift_chart.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace dc::broadcast_ui {

namespace {

constexpr f32 line_height = 22;
constexpr f32 hour_width = 64;   ///< The space for the hour, also with AM and PM.
constexpr f32 value_width = 64;  ///< The space for the difference.
constexpr f32 bar_height = 8;

/// The bars have the full width only from this difference, so that a good day looks good.
constexpr s64 least_scale_ms = 10'000;

}  // namespace

/// The name is for screen readers.
DriftChart::DriftChart() {
    set_accessible_name("Largest difference in each hour");
}

/// Puts the lines from the top.
ui::Rect DriftChart::line_rect(usize index) const noexcept {
    return {bounds().x, bounds().y + static_cast<f32>(index) * line_height, bounds().width, line_height};
}

/// Starts in the middle. A bar is at least 2 pixels wide.
ui::Rect DriftChart::bar_rect(usize index) const noexcept {
    s64 most = least_scale_ms;
    for (const DriftBar& bar : bars_) {
        most = std::max<s64>(most, std::llabs(bar.drift_ms));
    }
    const ui::Rect line = line_rect(index);
    const f32 half = std::max(0.0F, line.width - hour_width - value_width) / 2;
    const f32 middle = line.x + hour_width + half;
    const f64 part = static_cast<f64>(bars_[index].drift_ms) / static_cast<f64>(most);
    const f32 width = std::max(2.0F, std::abs(static_cast<f32>(part)) * half);
    return {part < 0 ? middle - width : middle, line.y + (line_height - bar_height) / 2, width, bar_height};
}

/// Writes one part for each hour.
std::string DriftChart::accessible_value() const {
    std::string text;
    for (const DriftBar& bar : bars_) {
        text += (text.empty() ? "" : ", ") + bar.hour + " " + bar.text;
    }
    return text;
}

/// Takes the full width.
ui::Size DriftChart::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, static_cast<f32>(bars_.size()) * line_height};
}

/// The text has the same meaning as the color.
void DriftChart::paint(ui::Painter& painter, ui::Context& ctx) const {
    const ui::Theme& theme = ctx.theme();
    const ui::TextStyle style{theme.metrics.small_size, 400, 100, true};
    for (usize i = 0; i < bars_.size(); ++i) {
        const DriftBar& bar = bars_[i];
        const ui::Rect line = line_rect(i);
        const ui::Rect r = bar_rect(i);
        const f32 middle = bar.drift_ms < 0 ? r.right() : r.x;
        const ui::TextRun& hour = ctx.font().shape(bar.hour, style);
        const f32 baseline = line.y + (line_height + hour.ascent) / 2 - 2;
        painter.draw_text(hour, {line.x, baseline}, theme.colors.text_muted);
        painter.fill_rect(r, bar.on_time ? theme.colors.meter_low : theme.colors.meter_mid, 2);
        painter.stroke_line({middle, line.y + 3}, {middle, line.bottom() - 3}, {theme.colors.text_muted, 1});
        const ui::TextRun& value = ctx.font().shape(bar.text, style);
        painter.draw_text(value, {line.right() - value.width, baseline}, theme.colors.text);
    }
}

}  // namespace dc::broadcast_ui
