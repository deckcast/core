// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The time line of a night: the blocks with the color of their program, the hours and the present time.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/venue/night.hpp>
#include <deckcast/venue_ui/night_text.hpp>

#include <functional>
#include <string>
#include <utility>

namespace dc::venue_ui {

/// Shows the blocks of a night in proportion to their length. The arrow keys select a block, and Enter or a double
/// click opens it.
class NightTimeline final : public ui::Widget {
public:
    /// Makes an empty time line with the clock of the venue.
    explicit NightTimeline(VenueClock clock);

    /// Shows a plan. The selection stays on the same block when the block is still there.
    void set_plan(const venue::NightPlan& plan);

    /// Moves the mark of the present time.
    void set_now(s64 now_ms) noexcept { now_ms_ = now_ms; }

    /// Sets the function that opens a block.
    void on_open(std::function<void(const venue::NightBlock&)> fn) { on_open_ = std::move(fn); }

    /// Gives the selected block, or nullptr.
    [[nodiscard]] const venue::NightBlock* selected() const noexcept;

    /// Gives the rectangle of a block, by its index in the plan.
    [[nodiscard]] ui::Rect block_rect(usize index) const noexcept;

    /// Gives the horizontal position of a time.
    [[nodiscard]] f32 x_of(s64 time_ms) const noexcept;

    /// Gives true.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::list.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::list; }
    /// Gives the selected block with its program and its times.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the full width and the height of the three lines.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the blocks, the hours and the present time.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;
    /// Selects or opens the block under the pointer.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) override;
    /// Moves the selection, or opens the block.
    bool on_key(ui::Context& ctx, const ui::KeyEvent& event) override;

private:
    /// Gives the lane of the blocks.
    [[nodiscard]] ui::Rect lane() const noexcept;
    /// Paints one block.
    void paint_block(ui::Painter& painter, ui::Context& ctx, usize index) const;
    /// Paints the hours below the blocks. It leaves out hours that do not have the space.
    void paint_hours(ui::Painter& painter, ui::Context& ctx) const;
    /// Paints the line and the text of the present time.
    void paint_now(ui::Painter& painter, ui::Context& ctx) const;

    VenueClock clock_;
    venue::NightPlan plan_;
    s64 starts_ms_{0};  ///< The left end: the start of the night or of its first block.
    s64 ends_ms_{1};    ///< The right end.
    s64 now_ms_{0};
    venue::BlockId selected_{0};
    std::function<void(const venue::NightBlock&)> on_open_;
};

}  // namespace dc::venue_ui
