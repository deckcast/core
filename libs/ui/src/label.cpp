// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/label.hpp>

#include "draw_util.hpp"

namespace dc::ui {

/// Makes a label with a text and a role.
Label::Label(std::string text, TextRole role, TextAlign align) : text_(std::move(text)), role_(role), align_(align) {}

/// Changes the text.
void Label::set_text(std::string text) {
    text_ = std::move(text);
}

/// Gives the style that the role gives.
TextStyle Label::style_for(TextRole role, const Theme& theme) noexcept {
    const Metrics& m = theme.metrics;
    switch (role) {
        case TextRole::body: return {m.body_size, 400};
        case TextRole::caption: return {m.caption_size, 400};
        case TextRole::small: return {m.small_size, 400, 100, true};
        case TextRole::heading: return {m.heading_size, 700};
        case TextRole::display: return {m.display_size, 700, 125, true};
        case TextRole::value: return {m.caption_size, 400, 100, true};
    }
    return {m.body_size, 400};
}

/// Gives the size of the text.
Size Label::measure_content(Context& ctx, Size) {
    const TextRun& run = ctx.font().shape(text_, style_for(role_, ctx.theme()));
    return {run.width, run.height()};
}

/// Paints the text, centered on the height of the bounds.
void Label::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const TextRun& run = ctx.font().shape(text_, style_for(role_, t));
    Color color = t.colors.text;
    if (role_ == TextRole::caption || role_ == TextRole::small) {
        color = t.colors.text_muted;
    }
    if (accent_) {
        color = t.colors.accent;
    }
    if (!enabled()) {
        color = t.colors.text_disabled;
    }
    const Rect b = bounds();
    float x = b.x;
    if (align_ == TextAlign::center) {
        x = b.x + (b.width - run.width) / 2;
    } else if (align_ == TextAlign::right) {
        x = b.right() - run.width;
    }
    p.draw_text(run, {x, detail::baseline_in(b, run)}, color);
}

}  // namespace dc::ui
