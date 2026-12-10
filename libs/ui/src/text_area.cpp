// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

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

constexpr float inset_x = 10.0f;       ///< The space between the border and the text, on the left and the right.
constexpr float inset_y = 8.0f;        ///< The space between the border and the text, at the top and the bottom.
constexpr float min_width = 240.0f;    ///< The smallest width of the field.
constexpr float caret_width = 1.5f;    ///< The width of the caret.
constexpr float newline_width = 6.0f;  ///< The width of the selection mark for a selected line break.
constexpr double blink_half = 0.53;    ///< The time that the caret shows, and then hides, in seconds.

/// Tells if a byte is part of a word: an ASCII letter or digit, or a byte of a non-ASCII character.
bool word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || std::isalnum(u) != 0;
}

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
TextArea::TextArea(std::string text, std::string placeholder)
    : text_(std::move(text)), placeholder_(std::move(placeholder)), caret_(text_.size()), anchor_(text_.size()) {
    lines_.push_back(TextLine{0, text_.size(), text_.size(), 0});
}

/// Replaces the text and puts the caret at the end.
void TextArea::set_text(std::string text) {
    text_ = std::move(text);
    preedit_.clear();
    shown_.clear();
    preedit_caret_ = 0;
    caret_ = anchor_ = text_.size();
    wrap_width_ = -1;  // The next layout wraps the new text and scrolls to the caret.
    reveal_pending_ = true;
    lines_.assign(1, TextLine{0, text_.size(), text_.size(), 0});
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Selects from anchor to caret, with both limited to the text size.
void TextArea::select(std::size_t anchor, std::size_t caret) noexcept {
    anchor_ = std::min(anchor, text_.size());
    caret_ = std::min(caret, text_.size());
}

/// Gives the selected text.
std::string TextArea::selected_text() const {
    const std::size_t a = std::min(anchor_, caret_);
    const std::size_t b = std::max(anchor_, caret_);
    return text_.substr(a, b - a);
}

/// Gives the area of the text inside the box.
Rect TextArea::text_area() const noexcept {
    return bounds().inset(Insets{inset_x, inset_y, inset_x, inset_y});
}

/// Gives the height of the rows and the smallest width.
Size TextArea::measure_content(Context& ctx, Size available) {
    const float lh = line_height(area_style(ctx.theme()));
    return {std::max(min_width, std::min(available.width, 480.0f)), lh * static_cast<float>(rows_) + 2 * inset_y};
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
std::size_t TextArea::line_of(std::size_t offset) const noexcept {
    const auto it = std::upper_bound(lines_.begin(), lines_.end(), offset,
                                     [](std::size_t o, const TextLine& l) { return o < l.begin; });
    return it == lines_.begin() ? 0 : static_cast<std::size_t>(it - lines_.begin()) - 1;
}

/// Gives the x position of an offset in its line. An offset after the last character gives the line width.
float TextArea::x_in_line(Context& ctx, std::size_t line, std::size_t offset) const {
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
std::size_t TextArea::offset_in_line(Context& ctx, std::size_t line, float x) const {
    const TextLine& l = lines_[line];
    const TextRun& run =
        ctx.font().shape(std::string_view(shown()).substr(l.begin, l.end - l.begin), area_style(ctx.theme()));
    for (std::size_t i = 0; i < run.glyphs.size(); ++i) {
        const Glyph& g = run.glyphs[i];
        const float end = i + 1 < run.glyphs.size() ? run.glyphs[i + 1].x : run.width;
        if (x < (g.x + end) / 2) {
            return l.begin + g.cluster;
        }
    }
    return l.end;
}

/// Gives the offset under a point in window coordinates.
std::size_t TextArea::offset_at(Context& ctx, Point p) const {
    const Rect area = text_area();
    const float lh = line_height(area_style(ctx.theme()));
    const float row = std::floor((p.y - area.y + scroll_y_) / lh);
    const auto last = static_cast<float>(lines_.size() - 1);
    const auto line = static_cast<std::size_t>(std::clamp(row, 0.0f, last));
    return offset_in_line(ctx, line, p.x - area.x);
}

/// Gives the start of the next UTF-8 character after an offset.
std::size_t TextArea::next_char(std::size_t offset) const noexcept {
    if (offset >= text_.size()) {
        return text_.size();
    }
    std::size_t i = offset + 1;
    while (i < text_.size() && continuation(text_[i])) {
        ++i;
    }
    return i;
}

/// Gives the start of the UTF-8 character before an offset.
std::size_t TextArea::previous_char(std::size_t offset) const noexcept {
    if (offset == 0) {
        return 0;
    }
    std::size_t i = offset - 1;
    while (i > 0 && continuation(text_[i])) {
        --i;
    }
    return i;
}

/// Skips the spaces and marks after the offset, then the word.
std::size_t TextArea::next_word(std::size_t offset) const noexcept {
    std::size_t i = offset;
    while (i < text_.size() && !word_byte(text_[i])) {
        ++i;
    }
    while (i < text_.size() && word_byte(text_[i])) {
        ++i;
    }
    return i;
}

/// Skips the spaces and marks before the offset, then the word.
std::size_t TextArea::previous_word(std::size_t offset) const noexcept {
    std::size_t i = offset;
    while (i > 0 && !word_byte(text_[i - 1])) {
        --i;
    }
    while (i > 0 && word_byte(text_[i - 1])) {
        --i;
    }
    return i;
}

/// Gives the largest scroll value: the text height less the area height.
float TextArea::max_scroll(const Theme& theme) const noexcept {
    const float lh = line_height(area_style(theme));
    return std::max(0.0f, lh * static_cast<float>(lines_.size()) - text_area().height);
}

/// Scrolls so that the caret line is in view.
void TextArea::reveal_caret(Context& ctx) {
    const float lh = line_height(area_style(ctx.theme()));
    const float top = lh * static_cast<float>(line_of(shown_caret()));
    const float height = text_area().height;
    if (top < scroll_y_) {
        scroll_y_ = top;
    } else if (top + lh > scroll_y_ + height) {
        scroll_y_ = top + lh - height;
    }
    scroll_y_ = std::clamp(scroll_y_, 0.0f, max_scroll(ctx.theme()));
}

/// Starts the caret blink again.
void TextArea::restart_blink(Context& ctx) {
    blink_start_ = ctx.now();
    caret_visible_ = true;
    ctx.invalidate();
}

/// Moves the caret, and the anchor too when extend is false.
void TextArea::move_caret(Context& ctx, std::size_t offset, bool extend, bool keep_x) {
    caret_ = std::min(offset, text_.size());
    if (!extend) {
        anchor_ = caret_;
    }
    if (!keep_x) {
        goal_x_ = -1;
    }
    reveal_caret(ctx);
    restart_blink(ctx);
}

/// Moves the caret up or down by lines, at the x position where the vertical moves started.
void TextArea::move_lines(Context& ctx, int delta, bool extend) {
    const std::size_t line = line_of(caret_);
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
    move_caret(ctx, offset_in_line(ctx, static_cast<std::size_t>(target), goal_x_), extend, true);
}

/// Replaces the selection with text, wraps again, puts the caret after the text and calls the change function.
void TextArea::replace_selection(Context& ctx, std::string_view text) {
    if (read_only_) {
        return;
    }
    const std::size_t a = std::min(anchor_, caret_);
    const std::size_t b = std::max(anchor_, caret_);
    text_.replace(a, b - a, text);
    rewrap(ctx);
    move_caret(ctx, a + text.size(), false);
    if (on_change_) {
        on_change_(text_);
    }
}

/// Removes the text between two offsets, wraps again and calls the change function.
void TextArea::erase(Context& ctx, std::size_t from, std::size_t to) {
    if (read_only_) {
        return;
    }
    const std::size_t a = std::min(from, to);
    const std::size_t b = std::max(from, to);
    if (a == b) {
        return;
    }
    text_.erase(a, b - a);
    rewrap(ctx);
    move_caret(ctx, a, false);
    if (on_change_) {
        on_change_(text_);
    }
}

/// Removes the composed text and wraps the text without it.
void TextArea::drop_composition(Context& ctx) {
    preedit_.clear();
    shown_.clear();
    preedit_caret_ = 0;
    rewrap(ctx);
    restart_blink(ctx);
}

/// Stores the composed text and wraps the text with it. The first composed text removes the selection, as typed
/// text does. Empty text ends the composition.
bool TextArea::on_composition(Context& ctx, const CompositionEvent& e) {
    if (read_only_) {
        return false;
    }
    if (e.text.empty()) {
        if (!preedit_.empty()) {
            drop_composition(ctx);
        }
        return true;
    }
    if (preedit_.empty() && anchor_ != caret_) {
        replace_selection(ctx, {});
    }
    preedit_ = e.text;
    preedit_caret_ = std::min(e.caret, preedit_.size());
    shown_ = text_;
    shown_.insert(caret_, preedit_);
    rewrap(ctx);
    reveal_caret(ctx);
    restart_blink(ctx);
    return true;
}

/// Gives the caret rectangle in window coordinates.
Rect TextArea::caret_rect(Context& ctx) const {
    const TextStyle style = area_style(ctx.theme());
    const float lh = line_height(style);
    const float glyph_h = ctx.font().shape("Hg", style).height();
    const Rect area = text_area();
    const std::size_t line = line_of(shown_caret());
    const float top = area.y + lh * static_cast<float>(line) - scroll_y_;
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
    const float lh = line_height(style);
    const TextRun& sample = ctx.font().shape("Hg", style);
    const float ascent = sample.ascent;
    const float glyph_h = sample.height();
    const Rect area = text_area();
    p.push_clip(Rect{b.x + 1, area.y, b.width - 2, area.height});
    if (shown().empty()) {
        const TextRun& ph = ctx.font().shape(placeholder_, style);
        p.draw_text(ph, {area.x, area.y + (lh - glyph_h) / 2 + ascent}, on ? c.text_muted : c.text_disabled);
    }
    const std::size_t lo = std::min(anchor_, caret_);
    const std::size_t hi = std::max(anchor_, caret_);
    const auto first = static_cast<std::size_t>(std::max(0.0f, std::floor(scroll_y_ / lh)));
    for (std::size_t i = first; i < lines_.size(); ++i) {
        const float top = area.y + lh * static_cast<float>(i) - scroll_y_;
        if (top > area.bottom()) {
            break;
        }
        const TextLine& l = lines_[i];
        if (lo != hi && lo < l.next && hi > l.begin) {
            const float x1 = x_in_line(ctx, i, std::max(lo, l.begin));
            const bool to_end = hi >= l.next && i + 1 < lines_.size();
            const float x2 = to_end ? l.width + newline_width : x_in_line(ctx, i, hi);
            p.fill_rect(Rect{area.x + x1, top, x2 - x1, lh}, c.accent.with_alpha(focused() ? 0.35f : 0.18f));
        }
        if (l.end > l.begin) {
            const TextRun& run = ctx.font().shape(std::string_view(shown()).substr(l.begin, l.end - l.begin), style);
            p.draw_text(run, {area.x, top + (lh - glyph_h) / 2 + ascent}, on ? c.text : c.text_disabled);
        }
        // The composed text has an underline on each line that it is on.
        const std::size_t ua = caret_;
        const std::size_t ub = caret_ + preedit_.size();
        if (ua < ub && ua < l.end && ub > l.begin) {
            const float x1 = x_in_line(ctx, i, std::max(ua, l.begin));
            const float x2 = x_in_line(ctx, i, std::min(ub, l.end));
            const float baseline = top + (lh - glyph_h) / 2 + ascent;
            p.fill_rect(Rect{area.x + x1, baseline + detail::composition_gap, x2 - x1, detail::composition_line},
                        c.accent);
        }
    }
    if (focused() && on && caret_visible_) {
        const std::size_t line = line_of(shown_caret());
        const float top = area.y + lh * static_cast<float>(line) - scroll_y_;
        const float x = x_in_line(ctx, line, shown_caret());
        p.fill_rect(Rect{area.x + x, top + (lh - glyph_h) / 2, caret_width, glyph_h}, c.text);
    }
    p.pop_clip();
}

/// Puts the caret on a press, selects a word on a double click and a paragraph on a triple click, selects on a
/// drag, and scrolls with the wheel.
bool TextArea::on_pointer(Context& ctx, const PointerEvent& e) {
    switch (e.type) {
        case PointerType::down: {
            if (e.button != PointerButton::left) {
                return false;
            }
            if (!preedit_.empty()) {
                // A click during a composition drops the composed text, so that the caret can move.
                drop_composition(ctx);
                ctx.root().cancel_composition();
            }
            const std::size_t at = offset_at(ctx, e.position);
            if (e.clicks >= 3) {
                const std::size_t start = text_.rfind('\n', at == 0 ? 0 : at - 1);
                const std::size_t para = start == std::string::npos || at == 0 ? 0 : start + 1;
                const std::size_t stop = std::min(text_.find('\n', at), text_.size());
                select(para, stop);
            } else if (e.clicks == 2) {
                const std::size_t start = at > 0 && word_byte(text_[at - 1]) ? previous_word(at) : at;
                select(start, next_word(start));
            } else {
                move_caret(ctx, at, (e.modifiers & mod_shift) != 0);
                dragging_ = true;
            }
            restart_blink(ctx);
            return true;
        }
        case PointerType::move:
            if (dragging_) {
                move_caret(ctx, offset_at(ctx, e.position), true);
                return true;
            }
            return false;
        case PointerType::up:
            if (dragging_) {
                dragging_ = false;
                return true;
            }
            return false;
        case PointerType::wheel: {
            const float most = max_scroll(ctx.theme());
            if (most <= 0 || e.wheel.y == 0) {
                return false;
            }
            const float lh = line_height(area_style(ctx.theme()));
            scroll_y_ = std::clamp(scroll_y_ + e.wheel.y * 3 * lh, 0.0f, most);
            ctx.invalidate();
            return true;
        }
        case PointerType::leave: return false;
    }
    return false;
}

/// Edits the text and moves the caret. Keys that the field does not use go to its parents.
bool TextArea::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    if (!preedit_.empty()) {
        // The input method uses the keys while it composes. A key that gets here ends the composition.
        if (e.key == Key::other && e.text.empty()) {
            return true;
        }
        drop_composition(ctx);
    }
    const bool shift = (e.modifiers & mod_shift) != 0;
    const bool command = (e.modifiers & mod_control) != 0;
    const bool word = command || (e.modifiers & mod_alt) != 0;
    const bool selected = anchor_ != caret_;
    const std::size_t lo = std::min(anchor_, caret_);
    const std::size_t hi = std::max(anchor_, caret_);

    if (command) {
        switch (e.character) {
            case 'a':
                select(0, text_.size());
                restart_blink(ctx);
                return true;
            case 'c':
                if (selected) {
                    ctx.set_clipboard_text(selected_text());
                }
                return true;
            case 'x':
                if (selected) {
                    ctx.set_clipboard_text(selected_text());
                    replace_selection(ctx, {});
                }
                return true;
            case 'v': {
                std::string paste = ctx.clipboard_text();
                std::erase(paste, '\r');  // Windows line breaks become one line feed.
                replace_selection(ctx, paste);
                return true;
            }
            default: break;
        }
    }

    const float lh = line_height(area_style(ctx.theme()));
    const int page = std::max(1, static_cast<int>(text_area().height / lh) - 1);
    switch (e.key) {
        case Key::left:
            if (selected && !shift) {
                move_caret(ctx, lo, false);
            } else {
                move_caret(ctx, word ? previous_word(caret_) : previous_char(caret_), shift);
            }
            return true;
        case Key::right:
            if (selected && !shift) {
                move_caret(ctx, hi, false);
            } else {
                move_caret(ctx, word ? next_word(caret_) : next_char(caret_), shift);
            }
            return true;
        case Key::up: move_lines(ctx, -1, shift); return true;
        case Key::down: move_lines(ctx, 1, shift); return true;
        case Key::page_up: move_lines(ctx, -page, shift); return true;
        case Key::page_down: move_lines(ctx, page, shift); return true;
        case Key::home: move_caret(ctx, command ? 0 : lines_[line_of(caret_)].begin, shift); return true;
        case Key::end: move_caret(ctx, command ? text_.size() : lines_[line_of(caret_)].end, shift); return true;
        case Key::backspace:
            if (selected) {
                replace_selection(ctx, {});
            } else {
                erase(ctx, word ? previous_word(caret_) : previous_char(caret_), caret_);
            }
            return true;
        case Key::del:
            if (selected) {
                replace_selection(ctx, {});
            } else {
                erase(ctx, caret_, word ? next_word(caret_) : next_char(caret_));
            }
            return true;
        case Key::enter:
            if (read_only_) {
                return false;  // The dialog or the page uses Enter.
            }
            if (command) {
                if (on_submit_) {
                    on_submit_(text_);
                }
            } else {
                replace_selection(ctx, "\n");
            }
            return true;
        default: break;
    }

    if (!e.text.empty() && !command && !read_only_) {
        replace_selection(ctx, e.text);
        return true;
    }
    return false;
}

/// Shows and hides the caret at a fixed rate while the field has the focus.
bool TextArea::on_tick(Context& ctx) {
    if (!focused()) {
        dragging_ = false;
        return false;
    }
    const double elapsed = std::max(0.0, ctx.now() - blink_start_);
    const double halves = std::floor(elapsed / blink_half);
    const bool visible = std::fmod(halves, 2.0) == 0.0;
    ctx.request_tick_at(blink_start_ + (halves + 1) * blink_half);
    if (visible != caret_visible_) {
        caret_visible_ = visible;
        return true;
    }
    return false;
}

}  // namespace dc::ui
