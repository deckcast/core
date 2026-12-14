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
/// The time that the caret shows, and then hides, in seconds.
constexpr f64 blink_half = 0.53;

/// Tells if a byte is part of a word: an ASCII letter or digit, or a byte of a non-ASCII character.
bool word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || std::isalnum(u) != 0;
}

/// Tells if a byte starts a UTF-8 character (it is not a continuation byte).
bool starts_character(char c) noexcept {
    return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U;
}

}  // namespace

/// Makes a field with a text and a placeholder.
TextField::TextField(std::string text, std::string placeholder)
    : text_(std::move(text)), placeholder_(std::move(placeholder)), caret_(text_.size()), anchor_(text_.size()) {}

/// Replaces the text and puts the caret at the end.
void TextField::set_text(std::string text) {
    text_ = std::move(text);
    drop_composition();
    caret_ = anchor_ = text_.size();
}

/// Selects from anchor to caret, with both limited to the text size.
void TextField::select(usize anchor, usize caret) noexcept {
    anchor_ = std::min(anchor, text_.size());
    caret_ = std::min(caret, text_.size());
}

/// Gives the selected text.
std::string TextField::selected_text() const {
    const usize a = std::min(anchor_, caret_);
    const usize b = std::max(anchor_, caret_);
    return text_.substr(a, b - a);
}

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
    if (masked_) {
        return text_.size();
    }
    usize i = offset;
    while (i < text_.size() && !word_byte(text_[i])) {
        ++i;
    }
    while (i < text_.size() && word_byte(text_[i])) {
        ++i;
    }
    return i;
}

/// Skips the spaces and marks before the offset, then the word. A masked field goes to the start.
usize TextField::previous_word(usize offset) const noexcept {
    if (masked_) {
        return 0;
    }
    usize i = offset;
    while (i > 0 && !word_byte(text_[i - 1])) {
        --i;
    }
    while (i > 0 && word_byte(text_[i - 1])) {
        --i;
    }
    return i;
}

/// Starts the caret blink again.
void TextField::restart_blink(Context& ctx) {
    blink_start_ = ctx.now();
    caret_visible_ = true;
    ctx.invalidate();
}

/// Moves the caret, and the anchor too when extend is false.
void TextField::move_caret(Context& ctx, usize offset, bool extend) {
    caret_ = std::min(offset, text_.size());
    if (!extend) {
        anchor_ = caret_;
    }
    restart_blink(ctx);
}

/// Replaces the selection with text, puts the caret after it and calls the change function.
void TextField::replace_selection(Context& ctx, std::string_view text) {
    const usize a = std::min(anchor_, caret_);
    const usize b = std::max(anchor_, caret_);
    text_.replace(a, b - a, text);
    caret_ = anchor_ = a + text.size();
    restart_blink(ctx);
    if (on_change_) {
        on_change_(text_);
    }
}

/// Removes the text between two offsets, puts the caret there and calls the change function.
void TextField::erase(Context& ctx, usize from, usize to) {
    const usize a = std::min(from, to);
    const usize b = std::max(from, to);
    if (a == b) {
        return;
    }
    text_.erase(a, b - a);
    caret_ = anchor_ = a;
    restart_blink(ctx);
    if (on_change_) {
        on_change_(text_);
    }
}

/// Removes the composed text.
void TextField::drop_composition() noexcept {
    preedit_.clear();
    shown_.clear();
    preedit_caret_ = 0;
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

/// Stores the composed text. The first composed text removes the selection, as typed text does. Empty text ends
/// the composition.
bool TextField::on_composition(Context& ctx, const CompositionEvent& e) {
    if (e.text.empty()) {
        if (!preedit_.empty()) {
            drop_composition();
            restart_blink(ctx);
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
    restart_blink(ctx);
    return true;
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

/// Puts the caret on a press, selects a word on a double click and all on a triple click, and selects on a drag.
bool TextField::on_pointer(Context& ctx, const PointerEvent& e) {
    const auto offset_for = [&](Point pos) {
        const std::string text = drawn(text_);
        const TextRun& run = ctx.font().shape(text, style(ctx.theme()));
        return text_offset(text_, offset_at(run, text.size(), pos.x - text_area(ctx.theme()).x + scroll_x_));
    };
    switch (e.type) {
        case PointerType::down: {
            if (e.button != PointerButton::left) {
                return false;
            }
            if (!preedit_.empty()) {
                // A click during a composition drops the composed text, so that the caret can move.
                drop_composition();
                ctx.root().cancel_composition();
            }
            const usize at = offset_for(e.position);
            if (e.clicks >= 3) {
                select_all();
            } else if (e.clicks == 2 && masked_) {
                select_all();
            } else if (e.clicks == 2) {
                const usize start = at > 0 && word_byte(text_[at - 1]) ? previous_word(at) : at;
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
                move_caret(ctx, offset_for(e.position), true);
                return true;
            }
            return false;
        case PointerType::up:
            if (dragging_) {
                dragging_ = false;
                return true;
            }
            return false;
        case PointerType::wheel:
        case PointerType::leave: return false;
    }
    return false;
}

/// Edits the text and moves the caret. Keys that the field does not use go to its parents.
bool TextField::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    if (!preedit_.empty()) {
        // The input method uses the keys while it composes. A key that gets here ends the composition.
        if (e.key == Key::other && e.text.empty()) {
            return true;
        }
        drop_composition();
    }
    const bool shift = (e.modifiers & mod_shift) != 0;
    const bool command = (e.modifiers & mod_control) != 0;
    const bool word = command || (e.modifiers & mod_alt) != 0;
    const bool selected = anchor_ != caret_;
    const usize lo = std::min(anchor_, caret_);
    const usize hi = std::max(anchor_, caret_);

    if (command) {
        switch (e.character) {
            case 'a':
                select_all();
                restart_blink(ctx);
                return true;
            case 'c':
                if (selected && !masked_) {
                    ctx.set_clipboard_text(selected_text());
                }
                return true;
            case 'x':
                if (selected && !masked_) {
                    ctx.set_clipboard_text(selected_text());
                    replace_selection(ctx, {});
                }
                return true;
            case 'v': {
                std::string paste = ctx.clipboard_text();
                // One line only: a line break ends the pasted text.
                paste = paste.substr(0, paste.find_first_of("\r\n"));
                replace_selection(ctx, paste);
                return true;
            }
            default: break;
        }
    }

    switch (e.key) {
        case Key::left:
            if (selected && !shift) {
                move_caret(ctx, lo, false);
            } else {
                move_caret(ctx, word ? previous_word(caret_) : previous_stop(ctx, caret_), shift);
            }
            return true;
        case Key::right:
            if (selected && !shift) {
                move_caret(ctx, hi, false);
            } else {
                move_caret(ctx, word ? next_word(caret_) : next_stop(ctx, caret_), shift);
            }
            return true;
        case Key::home: move_caret(ctx, 0, shift); return true;
        case Key::end: move_caret(ctx, text_.size(), shift); return true;
        case Key::backspace:
            if (selected) {
                replace_selection(ctx, {});
            } else {
                erase(ctx, word ? previous_word(caret_) : previous_stop(ctx, caret_), caret_);
            }
            return true;
        case Key::del:
            if (selected) {
                replace_selection(ctx, {});
            } else {
                erase(ctx, caret_, word ? next_word(caret_) : next_stop(ctx, caret_));
            }
            return true;
        case Key::enter:
            if (on_submit_) {
                on_submit_(text_);
            }
            return true;
        default: break;
    }

    if (!e.text.empty() && !command) {
        replace_selection(ctx, e.text);
        return true;
    }
    return false;
}

/// Shows and hides the caret at a fixed rate while the field has the focus.
bool TextField::on_tick(Context& ctx) {
    if (!focused()) {
        dragging_ = false;
        return false;
    }
    const f64 elapsed = std::max(0.0, ctx.now() - blink_start_);
    const f64 halves = std::floor(elapsed / blink_half);
    const bool visible = std::fmod(halves, 2.0) == 0.0;
    // Ask for a tick at the next change only, so that a focused field does not paint each frame.
    ctx.request_tick_at(blink_start_ + (halves + 1) * blink_half);
    if (visible != caret_visible_) {
        caret_visible_ = visible;
        return true;
    }
    return false;
}

}  // namespace dc::ui
