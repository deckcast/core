// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/text_area.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/painter.hpp>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

constexpr f32 inset_x = 10.0f;       ///< The space between the border and the text, on the left and the right.
constexpr f32 inset_y = 8.0f;        ///< The space between the border and the text, at the top and the bottom.
constexpr f32 min_width = 240.0f;    ///< The smallest width of the field.
constexpr f32 caret_width = 1.5f;    ///< The width of the caret.
constexpr f32 newline_width = 6.0f;  ///< The width of the selection mark for a selected line break.

/// Tells if a byte continues a UTF-8 character.
bool continuation(char c) noexcept {
    return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

/// Gives the text style of the field: the body size at the regular weight.
TextStyle area_style(const Theme& t) noexcept {
    return {t.metrics.body_size, 400};
}

}  // namespace

/// Makes a field with a text and a placeholder.
TextArea::TextArea(std::string text, std::string placeholder) : EditableText(std::move(text), std::move(placeholder)) {
    lines_.push_back(TextLine{0, text_.size(), text_.size(), 0});
}

/// Asks for a new wrap and a scroll to the caret at the next layout.
void TextArea::text_replaced() {
    wrap_width_ = -1;  // The next layout wraps the new text and scrolls to the caret.
    reveal_pending_ = true;
    lines_.assign(1, TextLine{0, text_.size(), text_.size(), 0});
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Gives the area of the text inside the box.
Rect TextArea::text_area() const noexcept {
    return bounds().inset(Insets{inset_x, inset_y, inset_x, inset_y});
}

/// Gives the height of the rows and the smallest width.
Size TextArea::measure_content(Context& ctx, Size available) {
    const f32 lh = line_height(area_style(ctx.theme()));
    return {std::max(min_width, std::min(available.width, 480.0f)), lh * static_cast<f32>(rows_) + 2 * inset_y};
}

/// Wraps the text again when the width changed.
void TextArea::arrange_content(Context& ctx) {
    if (text_area().width != wrap_width_) {
        rewrap(ctx);
    }
    if (reveal_pending_ && !bounds().empty()) {
        reveal_pending_ = false;
        reveal_caret(ctx);
    }
    scroll_y_ = std::clamp(scroll_y_, 0.0f, max_scroll(ctx.theme()));
}

/// Wraps the text at the width of the text area. The caret needs a little room at the end of a line.
void TextArea::rewrap(Context& ctx) {
    wrap_width_ = text_area().width;
    lines_ = wrap_text(ctx.font(), shown(), area_style(ctx.theme()), std::max(1.0f, wrap_width_ - caret_width));
}

/// Gives the index of the last line that starts at or before an offset.
usize TextArea::line_of(usize offset) const noexcept {
    const auto it =
        std::upper_bound(lines_.begin(), lines_.end(), offset, [](usize o, const TextLine& l) { return o < l.begin; });
    return it == lines_.begin() ? 0 : static_cast<usize>(it - lines_.begin()) - 1;
}

/// Gives the x position of an offset in its line. An offset after the last character gives the line width.
f32 TextArea::x_in_line(Context& ctx, usize line, usize offset) const {
    const TextLine& l = lines_[line];
    if (offset <= l.begin) {
        return 0;
    }
    const TextRun& run =
        ctx.font().shape(std::string_view(shown()).substr(l.begin, l.end - l.begin), area_style(ctx.theme()));
    if (offset >= l.end) {
        return run.width;
    }
    for (const Glyph& g : run.glyphs) {
        if (l.begin + g.cluster >= offset) {
            return g.x;
        }
    }
    return run.width;
}

/// Gives the caret stop in a line nearest to x: the start of the glyph under x, or of the next glyph when x is in
/// the right half of the glyph.
usize TextArea::offset_in_line(Context& ctx, usize line, f32 x) const {
    const TextLine& l = lines_[line];
    const TextRun& run =
        ctx.font().shape(std::string_view(shown()).substr(l.begin, l.end - l.begin), area_style(ctx.theme()));
    for (usize i = 0; i < run.glyphs.size(); ++i) {
        const Glyph& g = run.glyphs[i];
        const f32 end = i + 1 < run.glyphs.size() ? run.glyphs[i + 1].x : run.width;
        if (x < (g.x + end) / 2) {
            return l.begin + g.cluster;
        }
    }
    return l.end;
}

/// Gives the offset under a point in window coordinates.
usize TextArea::offset_at_point(Context& ctx, Point p) const {
    const Rect area = text_area();
    const f32 lh = line_height(area_style(ctx.theme()));
    const f32 row = std::floor((p.y - area.y + scroll_y_) / lh);
    const auto last = static_cast<f32>(lines_.size() - 1);
    const auto line = static_cast<usize>(std::clamp(row, 0.0f, last));
    return offset_in_line(ctx, line, p.x - area.x);
}

/// Gives the start of the next UTF-8 character after an offset.
usize TextArea::next_char(usize offset) const noexcept {
    if (offset >= text_.size()) {
        return text_.size();
    }
    usize i = offset + 1;
    while (i < text_.size() && continuation(text_[i])) {
        ++i;
    }
    return i;
}

/// Gives the start of the UTF-8 character before an offset.
usize TextArea::previous_char(usize offset) const noexcept {
    if (offset == 0) {
        return 0;
    }
    usize i = offset - 1;
    while (i > 0 && continuation(text_[i])) {
        --i;
    }
    return i;
}

/// Gives the largest scroll value: the text height less the area height.
f32 TextArea::max_scroll(const Theme& theme) const noexcept {
    const f32 lh = line_height(area_style(theme));
    return std::max(0.0f, lh * static_cast<f32>(lines_.size()) - text_area().height);
}

/// Scrolls so that the caret line is in view.
void TextArea::reveal_caret(Context& ctx) {
    const f32 lh = line_height(area_style(ctx.theme()));
    const f32 top = lh * static_cast<f32>(line_of(shown_caret()));
    const f32 height = text_area().height;
    if (top < scroll_y_) {
        scroll_y_ = top;
    } else if (top + lh > scroll_y_ + height) {
        scroll_y_ = top + lh - height;
    }
    scroll_y_ = std::clamp(scroll_y_, 0.0f, max_scroll(ctx.theme()));
}

/// Moves the caret and forgets the x position of Up and Down.
void TextArea::move_caret(Context& ctx, usize offset, bool extend) {
    move_caret(ctx, offset, extend, false);
}

/// Moves the caret, and the anchor too when extend is false.
void TextArea::move_caret(Context& ctx, usize offset, bool extend, bool keep_x) {
    set_caret(offset, extend);
    if (!keep_x) {
        goal_x_ = -1;
    }
    reveal_caret(ctx);
    restart_blink(ctx);
}

/// Moves the caret up or down by lines, at the x position where the vertical moves started.
void TextArea::move_lines(Context& ctx, int delta, bool extend) {
    const usize line = line_of(caret_);
    if (goal_x_ < 0) {
        goal_x_ = x_in_line(ctx, line, caret_);
    }
    const auto last = static_cast<long long>(lines_.size()) - 1;
    const long long target = std::clamp(static_cast<long long>(line) + delta, 0LL, last);
    if (target == static_cast<long long>(line)) {
        // On the first or the last line, Up and Down go to the ends of the text.
        move_caret(ctx, delta < 0 ? 0 : text_.size(), extend);
        return;
    }
    move_caret(ctx, offset_in_line(ctx, static_cast<usize>(target), goal_x_), extend, true);
}

/// Gives the start of the next UTF-8 character.
usize TextArea::next_stop(Context& /*ctx*/, usize offset) const {
    return next_char(offset);
}

/// Gives the start of the UTF-8 character before the offset.
usize TextArea::previous_stop(Context& /*ctx*/, usize offset) const {
    return previous_char(offset);
}

/// Removes each carriage return.
std::string TextArea::paste_text(std::string clipboard) const {
    std::erase(clipboard, '\r');
    return clipboard;
}

/// Selects from the line break before the offset to the line break after it.
void TextArea::select_block(usize offset) {
    const usize start = text_.rfind('\n', offset == 0 ? 0 : offset - 1);
    const usize para = start == std::string::npos || offset == 0 ? 0 : start + 1;
    const usize stop = std::min(text_.find('\n', offset), text_.size());
    select(para, stop);
}

/// Moves by lines and pages, and to the start or the end of the line (of the text with Ctrl).
bool TextArea::on_widget_key(Context& ctx, const KeyEvent& e, bool shift, bool command) {
    const f32 lh = line_height(area_style(ctx.theme()));
    const int page = std::max(1, static_cast<int>(text_area().height / lh) - 1);
    switch (e.key) {
        case Key::up: move_lines(ctx, -1, shift); return true;
        case Key::down: move_lines(ctx, 1, shift); return true;
        case Key::page_up: move_lines(ctx, -page, shift); return true;
        case Key::page_down: move_lines(ctx, page, shift); return true;
        case Key::home: move_caret(ctx, command ? 0 : lines_[line_of(caret_)].begin, shift); return true;
        case Key::end: move_caret(ctx, command ? text_.size() : lines_[line_of(caret_)].end, shift); return true;
        default: return false;
    }
}

/// Adds a line break. Ctrl+Enter calls the submit function. A read-only field leaves Enter to the dialog or the page.
bool TextArea::on_enter(Context& ctx, bool command) {
    if (read_only_) {
        return false;
    }
    if (command) {
        if (on_submit_) {
            on_submit_(text_);
        }
    } else {
        replace_selection(ctx, "\n");
    }
    return true;
}

/// Scrolls three lines for each step of the wheel.
bool TextArea::on_wheel(Context& ctx, const PointerEvent& e) {
    const f32 most = max_scroll(ctx.theme());
    if (most <= 0 || e.wheel.y == 0) {
        return false;
    }
    const f32 lh = line_height(area_style(ctx.theme()));
    scroll_y_ = std::clamp(scroll_y_ + e.wheel.y * 3 * lh, 0.0f, most);
    ctx.invalidate();
    return true;
}

/// Wraps the text again.
void TextArea::text_edited(Context& ctx) {
    rewrap(ctx);
}

/// Wraps the shown text again, and scrolls to the caret while there is composed text.
void TextArea::composition_changed(Context& ctx) {
    rewrap(ctx);
    if (!preedit_.empty()) {
        reveal_caret(ctx);
    }
}

/// Gives the caret rectangle in window coordinates.
Rect TextArea::caret_rect(Context& ctx) const {
    const TextStyle style = area_style(ctx.theme());
    const f32 lh = line_height(style);
    const f32 glyph_h = ctx.font().shape("Hg", style).height();
    const Rect area = text_area();
    const usize line = line_of(shown_caret());
    const f32 top = area.y + lh * static_cast<f32>(line) - scroll_y_;
    return {area.x + x_in_line(ctx, line, shown_caret()), top + (lh - glyph_h) / 2, caret_width, glyph_h};
}

/// Paints the box, the selection, the lines in view, the caret and the placeholder.
void TextArea::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect& b = bounds();
    const bool on = enabled();
    p.fill_rect(b, c.field, t.metrics.radius);
    const Color border = focused() && on ? c.accent : c.line_strong;
    p.stroke_rect(b.inset(t.metrics.border / 2), Stroke{border, t.metrics.border}, t.metrics.radius);

    const TextStyle style = area_style(t);
    const f32 lh = line_height(style);
    const TextRun& sample = ctx.font().shape("Hg", style);
    const f32 ascent = sample.ascent;
    const f32 glyph_h = sample.height();
    const Rect area = text_area();
    p.push_clip(Rect{b.x + 1, area.y, b.width - 2, area.height});
    if (shown().empty()) {
        const TextRun& ph = ctx.font().shape(placeholder_, style);
        p.draw_text(ph, {area.x, area.y + (lh - glyph_h) / 2 + ascent}, on ? c.text_muted : c.text_disabled);
    }
    const usize lo = std::min(anchor_, caret_);
    const usize hi = std::max(anchor_, caret_);
    const auto first = static_cast<usize>(std::max(0.0f, std::floor(scroll_y_ / lh)));
    for (usize i = first; i < lines_.size(); ++i) {
        const f32 top = area.y + lh * static_cast<f32>(i) - scroll_y_;
        if (top > area.bottom()) {
            break;
        }
        const TextLine& l = lines_[i];
        if (lo != hi && lo < l.next && hi > l.begin) {
            const f32 x1 = x_in_line(ctx, i, std::max(lo, l.begin));
            const bool to_end = hi >= l.next && i + 1 < lines_.size();
            const f32 x2 = to_end ? l.width + newline_width : x_in_line(ctx, i, hi);
            p.fill_rect(Rect{area.x + x1, top, x2 - x1, lh}, c.accent.with_alpha(focused() ? 0.35f : 0.18f));
        }
        if (l.end > l.begin) {
            const TextRun& run = ctx.font().shape(std::string_view(shown()).substr(l.begin, l.end - l.begin), style);
            p.draw_text(run, {area.x, top + (lh - glyph_h) / 2 + ascent}, on ? c.text : c.text_disabled);
        }
        // The composed text has an underline on each line that it is on.
        const usize ua = caret_;
        const usize ub = caret_ + preedit_.size();
        if (ua < ub && ua < l.end && ub > l.begin) {
            const f32 x1 = x_in_line(ctx, i, std::max(ua, l.begin));
            const f32 x2 = x_in_line(ctx, i, std::min(ub, l.end));
            const f32 baseline = top + (lh - glyph_h) / 2 + ascent;
            p.fill_rect(Rect{area.x + x1, baseline + detail::composition_gap, x2 - x1, detail::composition_line},
                        c.accent);
        }
    }
    if (focused() && on && caret_visible_) {
        const usize line = line_of(shown_caret());
        const f32 top = area.y + lh * static_cast<f32>(line) - scroll_y_;
        const f32 x = x_in_line(ctx, line, shown_caret());
        p.fill_rect(Rect{area.x + x, top + (lh - glyph_h) / 2, caret_width, glyph_h}, c.text);
    }
    p.pop_clip();
}

}  // namespace dc::ui
