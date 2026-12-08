// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The shared state that widgets see: the theme, the font, the frame clock and the repaint flags.

#include <memory>

#include <deckcast/ui/font.hpp>
#include <deckcast/ui/theme.hpp>

namespace dc::ui {

/// The state that Root gives to every widget call.
class Context {
public:
    /// Makes a context with a theme and a font.
    Context(Theme theme, std::shared_ptr<Font> font);

    /// Gives the theme.
    [[nodiscard]] const Theme& theme() const noexcept { return theme_; }

    /// Changes the theme, and asks for a new layout and a repaint.
    void set_theme(const Theme& theme) noexcept;

    /// Gives the font.
    [[nodiscard]] Font& font() noexcept { return *font_; }

    /// Asks for a repaint of the window.
    void invalidate() noexcept { repaint_ = true; }

    /// Asks for a new layout and a repaint, for example after a text or size change.
    void invalidate_layout() noexcept {
        relayout_ = true;
        repaint_ = true;
    }

    /// Tells if a repaint is needed.
    [[nodiscard]] bool needs_repaint() const noexcept { return repaint_; }

    /// Tells if a new layout is needed.
    [[nodiscard]] bool needs_layout() const noexcept { return relayout_; }

    /// Gives the time of the current frame in seconds, from Root::tick.
    [[nodiscard]] double now() const noexcept { return now_; }

private:
    friend class Root;
    Theme theme_;
    std::shared_ptr<Font> font_;
    double now_{0};
    bool repaint_{true};
    bool relayout_{true};
};

}  // namespace dc::ui
