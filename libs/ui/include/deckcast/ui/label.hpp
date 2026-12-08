// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Static text in one line.

#include <string>

#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// The text roles of the widget set. Each role sets the size, weight and color of a Label.
enum class TextRole {
    body,     ///< Body text: 14 px, regular, text color.
    caption,  ///< Captions and units: 13 px, regular, muted color.
    small,    ///< Scale marks: 12 px, regular, muted color, tabular digits.
    heading,  ///< Card titles: 16 px, bold, text color.
    display,  ///< Large readouts such as the deck time: 26 px, bold, expanded, tabular digits.
    value,    ///< Values that change, such as "−3.0 dB": 13 px, text color, tabular digits.
};

/// How a Label places its text in its bounds.
enum class TextAlign {
    left,    ///< At the left edge.
    center,  ///< In the middle.
    right,   ///< At the right edge.
};

/// Static text: one line, or several lines when wrapping is on.
class Label : public Widget {
public:
    /// Makes a label with a text and a role.
    explicit Label(std::string text, TextRole role = TextRole::body, TextAlign align = TextAlign::left);

    /// Changes the text. The layout changes when the width of the text changes.
    void set_text(std::string text);
    /// Gives the text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    /// Turns line wrapping on or off. A wrapped label breaks its text into lines that fit in the width that its
    /// parent gives, and line feeds start new lines. The default is off: one line.
    void set_wrap(bool wrap) noexcept { wrap_ = wrap; }
    /// Tells if line wrapping is on.
    [[nodiscard]] bool wrap() const noexcept { return wrap_; }

    /// Uses the accent color for the text, for example for the "Accurate" result of a rip.
    void set_accent(bool accent) noexcept { accent_ = accent; }

    /// Gives the style that the role gives.
    [[nodiscard]] static TextStyle style_for(TextRole role, const Theme& theme) noexcept;

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::label; }
    /// Gives the text as the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return text_; }

protected:
    /// Gives the size of the text.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the text, centered on the height of the bounds. Wrapped lines go from the top.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string text_;
    TextRole role_;
    TextAlign align_;
    bool accent_{false};
    bool wrap_{false};
};

}  // namespace dc::ui
