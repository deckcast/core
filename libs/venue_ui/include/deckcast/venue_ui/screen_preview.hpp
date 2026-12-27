// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small picture of what a screen of the room shows.

#include <deckcast/client/screen_message.hpp>
#include <deckcast/ui/ui.hpp>

#include <string>
#include <vector>

namespace dc::venue_ui {

/// Gives the place of a zone on a screen with a position and a size. alone tells that no other zone is there, so a zone
/// that can grow fills the screen.
[[nodiscard]] ui::Rect zone_rect(const client::ZonePlace& place, const ui::Rect& screen, bool alone) noexcept;

/// Shows the zones of a screen in their places, with a sample of the content: the text, the first lines of the lyrics,
/// or a play sign for a video. It does not play the video.
class ScreenPreview final : public ui::Widget {
public:
    /// Shows a different picture.
    void set_zones(std::vector<client::ScreenZone> zones);
    /// Gives the picture.
    [[nodiscard]] const std::vector<client::ScreenZone>& zones() const noexcept { return zones_; }

    /// Gives Role::image.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::image; }
    /// Tells in words what the screen shows, for example "Video, lyrics".
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Takes the full width with the shape 16:9.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the zones from the bottom to the top.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;

private:
    std::vector<client::ScreenZone> zones_;
};

}  // namespace dc::venue_ui
