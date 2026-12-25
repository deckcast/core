// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The hour of a clockwheel as one strip: each slot has the width of its length.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::broadcast_ui {

/// One slot of the strip.
struct HourPart {
    s64 offset_ms{0};                              ///< The time after the full hour.
    s64 length_ms{0};                              ///< The length.
    std::string text;                              ///< The name of the slot.
    ui::ColorToken color{ui::ColorToken::accent};  ///< The color of the slot.
    bool hard{false};                              ///< The slot starts at its time.
};

/// Shows the slots of an hour, with a mark at each hard start and a scale of the minutes. The time after the last slot
/// is empty: songs fill it.
class HourStrip final : public ui::Widget {
public:
    /// Makes an empty strip.
    HourStrip();

    /// Replaces the slots.
    void show(std::vector<HourPart> parts) { parts_ = std::move(parts); }
    /// Marks a slot, for example the selected row of a table.
    void select(std::optional<usize> index) noexcept { selected_ = index; }

    /// Gives the rectangle of a slot, for the tests. A slot after the hour is empty.
    [[nodiscard]] ui::Rect part_rect(usize index) const noexcept;

    /// Gives Role::image. The table of the slots has the same data.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::image; }

protected:
    /// Gives the full width and the height of the strip and the scale.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the slots and the scale.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;

private:
    /// Gives the horizontal position of a time after the full hour.
    [[nodiscard]] f32 x_of(s64 offset_ms) const noexcept;

    std::vector<HourPart> parts_;
    std::optional<usize> selected_;
};

}  // namespace dc::broadcast_ui
