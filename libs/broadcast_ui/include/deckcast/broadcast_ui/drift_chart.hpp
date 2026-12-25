// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The largest difference from the plan in each hour, as bars that go to the left for early and to the right for late.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include <string>
#include <utility>
#include <vector>

namespace dc::broadcast_ui {

/// One bar of the chart.
struct DriftBar {
    std::string hour;    ///< The hour, for example "06:00".
    s64 drift_ms{0};     ///< The difference. Positive is late.
    std::string text;    ///< The difference as text, for example "+6 s".
    bool on_time{true};  ///< The difference is so small that nobody has to look at it.
};

/// Shows one line for each hour: the hour, the bar and the text. All the bars have the same scale.
class DriftChart final : public ui::Widget {
public:
    /// Makes an empty chart.
    DriftChart();

    /// Replaces the bars.
    void show(std::vector<DriftBar> bars) { bars_ = std::move(bars); }

    /// Gives the rectangle of a bar, for the tests.
    [[nodiscard]] ui::Rect bar_rect(usize index) const noexcept;

    /// Gives Role::image.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::image; }
    /// Gives all the hours with their differences.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives one line for each bar.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the lines.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;

private:
    /// Gives the rectangle of a line.
    [[nodiscard]] ui::Rect line_rect(usize index) const noexcept;

    std::vector<DriftBar> bars_;
};

}  // namespace dc::broadcast_ui
