// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/label.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/text_wrap.hpp>

#include <algorithm>
#include <cmath>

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
Size Label::measure_content(Context& ctx, Size available) {
    const TextStyle style = style_for(role_, ctx.theme());
    if (wrap_ && available.width > 0) {
        const auto lines = wrap_text(ctx.font(), text_, style, available.width);
        f32 w = 0;
        for (const TextLine& l : lines) {
            w = std::max(w, l.width);
        }
        const TextRun& run = ctx.font().shape(text_, style);
        const f32 h = run.height() + line_height(style) * static_cast<f32>(lines.size() - 1);
        return {std::ceil(w), std::ceil(h)};
    }
    const TextRun& run = ctx.font().shape(text_, style);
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
    if (wrap_) {
        const TextStyle style = style_for(role_, t);
        const f32 ascent = run.ascent;  // Read it first: wrap_text shapes other text.
        const auto lines = wrap_text(ctx.font(), text_, style, b.width);
        f32 baseline = b.y + ascent;
        for (const TextLine& l : lines) {
            const TextRun& line = ctx.font().shape(std::string_view(text_).substr(l.begin, l.end - l.begin), style);
            f32 lx = b.x;
            if (align_ == TextAlign::center) {
                lx = b.x + (b.width - l.width) / 2;
            } else if (align_ == TextAlign::right) {
                lx = b.right() - l.width;
            }
            p.draw_text(line, {lx, baseline}, color);
            baseline += line_height(style);
        }
        return;
    }
    f32 x = b.x;
    if (align_ == TextAlign::center) {
        x = b.x + (b.width - run.width) / 2;
    } else if (align_ == TextAlign::right) {
        x = b.right() - run.width;
    }
    p.draw_text(run, {x, detail::baseline_in(b, run)}, color);
}

}  // namespace dc::ui
