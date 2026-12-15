// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/text_field.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/root.hpp>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

/// The space between the border and the text.
constexpr f32 text_inset = 10.0f;
/// The smallest width of a field.
constexpr f32 min_width = 160.0f;
/// The width of the caret.
constexpr f32 caret_width = 1.5f;

/// Tells if a byte starts a UTF-8 character (it is not a continuation byte).
bool starts_character(char c) noexcept {
    return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U;
}

}  // namespace

/// Makes a field with a text and a placeholder.
TextField::TextField(std::string text, std::string placeholder)
    : EditableText(std::move(text), std::move(placeholder)) {}

/// Gives the body size of the theme at the regular weight.
TextStyle TextField::style(const Theme& theme) noexcept {
    return {theme.metrics.body_size, 400};
}

/// Gives the area of the text inside the box.
Rect TextField::text_area(const Theme& theme) const noexcept {
    (void)theme;
    return bounds().inset(Insets{text_inset, 0, text_inset, 0});
}

/// Gives the field height of the theme, and the width of the placeholder or the smallest width.
Size TextField::measure_content(Context& ctx, Size available) {
    (void)available;
    const Theme& t = ctx.theme();
    const f32 w = ctx.font().shape(placeholder_, style(t)).width + 2 * text_inset + 2;
    return {std::max(min_width, w), t.metrics.field_height};
}

/// Gives the x position of the glyph that starts at an offset, or the run width for the end of the text.
f32 TextField::x_of(const TextRun& run, usize text_size, usize offset) noexcept {
    if (offset >= text_size) {
        return run.width;
    }
    for (const Glyph& g : run.glyphs) {
        if (g.cluster >= offset) {
            return g.x;
        }
    }
    return run.width;
}

/// Gives the caret stop nearest to x: the start of the glyph under x, or the start of the next glyph when x is in
/// the right half of the glyph.
usize TextField::offset_at(const TextRun& run, usize text_size, f32 x) noexcept {
    for (usize i = 0; i < run.glyphs.size(); ++i) {
        const Glyph& g = run.glyphs[i];
        const f32 end = i + 1 < run.glyphs.size() ? run.glyphs[i + 1].x : run.width;
        if (x < (g.x + end) / 2) {
            return g.cluster;
        }
    }
    return text_size;
}

/// Counts the characters, and gives a * for each when the field is masked.
std::string TextField::drawn(const std::string& text) const {
    if (!masked_) {
        return text;
    }
    return std::string(static_cast<usize>(std::count_if(text.begin(), text.end(), starts_character)), '*');
}

/// Counts the characters before the offset when the field is masked.
usize TextField::drawn_offset(const std::string& text, usize offset) const noexcept {
    if (!masked_) {
        return offset;
    }
    const auto end = text.begin() + static_cast<std::ptrdiff_t>(std::min(offset, text.size()));
    return static_cast<usize>(std::count_if(text.begin(), end, starts_character));
}

/// Finds the start of the character with that number when the field is masked.
usize TextField::text_offset(const std::string& text, usize drawn) const noexcept {
    if (!masked_) {
        return drawn;
    }
    usize count = 0;
    for (usize i = 0; i < text.size(); ++i) {
        if (starts_character(text[i])) {
            if (count == drawn) {
                return i;
            }
            ++count;
        }
    }
    return text.size();
}

/// Gives the text, or a * for each character when the field is masked.
std::string TextField::accessible_value() const {
    return drawn(text_);
}

/// Gives the smallest cluster start after the offset, or the end of the text. A masked field stops at each
/// character.
usize TextField::next_stop(Context& ctx, usize offset) const {
    if (masked_) {
        usize i = std::min(offset + 1, text_.size());
        while (i < text_.size() && !starts_character(text_[i])) {
            ++i;
        }
        return i;
    }
    const TextRun& run = ctx.font().shape(text_, style(ctx.theme()));
    usize best = text_.size();
    for (const Glyph& g : run.glyphs) {
        if (g.cluster > offset && g.cluster < best) {
            best = g.cluster;
        }
    }
    return best;
}

/// Gives the largest cluster start before the offset, or 0. A masked field stops at each character.
usize TextField::previous_stop(Context& ctx, usize offset) const {
    if (masked_) {
        usize i = std::min(offset, text_.size());
        if (i > 0) {
            --i;
        }
        while (i > 0 && !starts_character(text_[i])) {
            --i;
        }
        return i;
    }
    const TextRun& run = ctx.font().shape(text_, style(ctx.theme()));
    usize best = 0;
    for (const Glyph& g : run.glyphs) {
        if (g.cluster < offset && g.cluster > best) {
            best = g.cluster;
        }
    }
    return best;
}

/// Skips the spaces and marks after the offset, then the word. A masked field goes to the end.
usize TextField::next_word(usize offset) const noexcept {
    return masked_ ? text_.size() : EditableText::next_word(offset);
}

/// Skips the spaces and marks before the offset, then the word. A masked field goes to the start.
usize TextField::previous_word(usize offset) const noexcept {
    return masked_ ? 0 : EditableText::previous_word(offset);
}

/// Selects the word at the offset. A masked field has no words, so it selects all text.
void TextField::select_word_at(usize offset) {
    if (masked_) {
        select_all();
        return;
    }
    EditableText::select_word_at(offset);
}

/// Shapes the drawn text and finds the caret stop under the x position of the point.
usize TextField::offset_at_point(Context& ctx, Point p) const {
    const std::string text = drawn(text_);
    const TextRun& run = ctx.font().shape(text, style(ctx.theme()));
    return text_offset(text_, offset_at(run, text.size(), p.x - text_area(ctx.theme()).x + scroll_x_));
}

/// Keeps the text before the first line break.
std::string TextField::paste_text(std::string clipboard) const {
    clipboard.resize(std::min(clipboard.size(), clipboard.find_first_of("\r\n")));
    return clipboard;
}

/// Gives the caret rectangle in window coordinates, from the scroll of the last paint.
Rect TextField::caret_rect(Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect area = text_area(t);
    const std::string s = drawn(shown());
    const TextRun& run = ctx.font().shape(s, style(t));
    const f32 x = x_of(run, s.size(), drawn_offset(shown(), caret_ + preedit_caret_));
    const f32 h = run.height();
    return {area.x - scroll_x_ + x, area.y + (area.height - h) / 2, caret_width, h};
}

/// Paints the box, the selection, the text or the placeholder, and the caret. Scrolls the text so that the caret
/// is visible.
void TextField::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect& b = bounds();
    const bool on = enabled();
    p.fill_rect(b, c.field, t.metrics.radius);
    const Color border = focused() && on ? c.accent : c.line_strong;
    p.stroke_rect(b.inset(t.metrics.border / 2), Stroke{border, t.metrics.border}, t.metrics.radius);

    const Rect area = text_area(t);
    const std::string& source = shown();
    const std::string text = drawn(source);
    const auto at = [&](usize offset) { return drawn_offset(source, offset); };
    const TextRun& run = ctx.font().shape(text, style(t));
    const f32 caret_x = x_of(run, text.size(), at(caret_ + preedit_caret_));
    // Keep the caret in the area, and do not leave empty space on the right when the text is wider than the area.
    if (caret_x - scroll_x_ > area.width - caret_width) {
        scroll_x_ = caret_x - area.width + caret_width;
    }
    if (caret_x - scroll_x_ < 0) {
        scroll_x_ = caret_x;
    }
    scroll_x_ = std::clamp(scroll_x_, 0.0f, std::max(0.0f, run.width + caret_width - area.width));

    p.push_clip(area);
    const f32 x0 = area.x - scroll_x_;
    if (text.empty()) {
        const TextRun& ph = ctx.font().shape(placeholder_, style(t));
        p.draw_text(ph, {area.x, detail::baseline_in(area, ph)}, on ? c.text_muted : c.text_disabled);
    } else {
        const f32 baseline = detail::baseline_in(area, run);
        if (anchor_ != caret_) {
            const f32 sa = x_of(run, text.size(), at(std::min(anchor_, caret_)));
            const f32 sb = x_of(run, text.size(), at(std::max(anchor_, caret_)));
            const Rect sel{x0 + sa, baseline - run.ascent, sb - sa, run.height()};
            p.fill_rect(sel, c.accent.with_alpha(focused() ? 0.35f : 0.18f));
        }
        p.draw_text(run, {x0, baseline}, on ? c.text : c.text_disabled);
        if (!preedit_.empty()) {
            // The composed text has an underline, so that the user sees that it is not in the text yet.
            const f32 ua = x_of(run, text.size(), at(caret_));
            const f32 ub = x_of(run, text.size(), at(caret_ + preedit_.size()));
            p.fill_rect(Rect{x0 + ua, baseline + detail::composition_gap, ub - ua, detail::composition_line}, c.accent);
        }
    }
    if (focused() && on && caret_visible_) {
        const f32 h = run.height();
        const Rect caret{x0 + caret_x, area.y + (area.height - h) / 2, caret_width, h};
        p.fill_rect(caret, c.text);
    }
    p.pop_clip();
}

}  // namespace dc::ui
