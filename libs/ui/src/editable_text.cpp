// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/editable_text.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/root.hpp>

namespace dc::ui {

namespace {

/// The time that the caret shows, and then hides, in seconds.
constexpr f64 blink_half = 0.53;

}  // namespace

/// Keeps the text and the placeholder, and puts the caret and the anchor at the end of the text.
EditableText::EditableText(std::string text, std::string placeholder)
    : text_(std::move(text)), placeholder_(std::move(placeholder)), caret_(text_.size()), anchor_(text_.size()) {}

/// Replaces the text, removes the composed text, puts the caret at the end and tells the widget.
void EditableText::set_text(std::string text) {
    text_ = std::move(text);
    clear_composition();
    caret_ = anchor_ = text_.size();
    text_replaced();
}

/// Selects from anchor to caret, with both limited to the text size.
void EditableText::select(usize anchor, usize caret) noexcept {
    anchor_ = std::min(anchor, text_.size());
    caret_ = std::min(caret, text_.size());
}

/// Gives the text between the anchor and the caret.
std::string EditableText::selected_text() const {
    const usize a = std::min(anchor_, caret_);
    const usize b = std::max(anchor_, caret_);
    return text_.substr(a, b - a);
}

/// Gives true.
bool EditableText::editable() const noexcept {
    return true;
}

/// Gives true.
bool EditableText::can_copy() const noexcept {
    return true;
}

/// Gives the clipboard text as it is.
std::string EditableText::paste_text(std::string clipboard) const {
    return clipboard;
}

/// Skips the spaces and marks after the offset, then the word.
usize EditableText::next_word(usize offset) const noexcept {
    usize i = offset;
    while (i < text_.size() && !word_byte(text_[i])) {
        ++i;
    }
    while (i < text_.size() && word_byte(text_[i])) {
        ++i;
    }
    return i;
}

/// Skips the spaces and marks before the offset, then the word.
usize EditableText::previous_word(usize offset) const noexcept {
    usize i = offset;
    while (i > 0 && !word_byte(text_[i - 1])) {
        --i;
    }
    while (i > 0 && word_byte(text_[i - 1])) {
        --i;
    }
    return i;
}

/// Selects from the start of the word at the offset to its end.
void EditableText::select_word_at(usize offset) {
    const usize start = offset > 0 && word_byte(text_[offset - 1]) ? previous_word(offset) : offset;
    select(start, next_word(start));
}

/// Selects all text.
void EditableText::select_block(usize /*offset*/) {
    select_all();
}

/// Uses no key.
bool EditableText::on_widget_key(Context& /*ctx*/, const KeyEvent& /*e*/, bool /*shift*/, bool /*command*/) {
    return false;
}

/// Calls the submit function. With no function, the key goes to the parents, so that a dialog can accept.
bool EditableText::on_enter(Context& /*ctx*/, bool /*command*/) {
    if (!on_submit_) {
        return false;
    }
    on_submit_(text_);
    return true;
}

/// Does not use the wheel.
bool EditableText::on_wheel(Context& /*ctx*/, const PointerEvent& /*e*/) {
    return false;
}

/// Moves the caret and starts the blink again.
void EditableText::move_caret(Context& ctx, usize offset, bool extend) {
    set_caret(offset, extend);
    restart_blink(ctx);
}

/// Does nothing.
void EditableText::text_replaced() {}

/// Does nothing.
void EditableText::text_edited(Context& /*ctx*/) {}

/// Does nothing.
void EditableText::composition_changed(Context& /*ctx*/) {}

/// Puts the caret with a click, selects a word with a double click and a block with a triple click, and selects
/// with a drag.
bool EditableText::on_pointer(Context& ctx, const PointerEvent& e) {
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
            const usize at = offset_at_point(ctx, e.position);
            if (e.clicks >= 3) {
                select_block(at);
            } else if (e.clicks == 2) {
                select_word_at(at);
            } else {
                move_caret(ctx, at, (e.modifiers & mod_shift) != 0);
                dragging_ = true;
            }
            restart_blink(ctx);
            return true;
        }
        case PointerType::move:
            if (dragging_) {
                move_caret(ctx, offset_at_point(ctx, e.position), true);
                return true;
            }
            return false;
        case PointerType::up:
            if (dragging_) {
                dragging_ = false;
                return true;
            }
            return false;
        case PointerType::wheel: return on_wheel(ctx, e);
        case PointerType::leave: return false;
    }
    return false;
}

/// Uses the clipboard keys, the keys of the derived widget, then the caret and delete keys, Enter and typed text.
bool EditableText::on_key(Context& ctx, const KeyEvent& e) {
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
    const usize lo = std::min(anchor_, caret_);
    const usize hi = std::max(anchor_, caret_);

    if (command) {
        switch (e.character) {
            case 'a':
                select_all();
                restart_blink(ctx);
                return true;
            case 'c':
                if (selected && can_copy()) {
                    ctx.set_clipboard_text(selected_text());
                }
                return true;
            case 'x':
                if (selected && can_copy()) {
                    ctx.set_clipboard_text(selected_text());
                    replace_selection(ctx, {});
                }
                return true;
            case 'v': replace_selection(ctx, paste_text(ctx.clipboard_text())); return true;
            default: break;
        }
    }

    if (on_widget_key(ctx, e, shift, command)) {
        return true;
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
        case Key::enter: return on_enter(ctx, command);
        default: break;
    }

    if (!e.text.empty() && !command && editable()) {
        replace_selection(ctx, e.text);
        return true;
    }
    return false;
}

/// Shows and hides the caret at a fixed rate while the widget has the focus.
bool EditableText::on_tick(Context& ctx) {
    if (!focused()) {
        dragging_ = false;
        return false;
    }
    const f64 elapsed = std::max(0.0, ctx.now() - blink_start_);
    const f64 halves = std::floor(elapsed / blink_half);
    const bool visible = std::fmod(halves, 2.0) == 0.0;
    // Ask for a tick at the next change only, so that a focused widget does not paint each frame.
    ctx.request_tick_at(blink_start_ + (halves + 1) * blink_half);
    if (visible != caret_visible_) {
        caret_visible_ = visible;
        return true;
    }
    return false;
}

/// Stores the composed text. The first composed text removes the selection, as typed text does. Empty text ends
/// the composition.
bool EditableText::on_composition(Context& ctx, const CompositionEvent& e) {
    if (!editable()) {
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
    composition_changed(ctx);
    restart_blink(ctx);
    return true;
}

/// Replaces the selection, tells the widget, moves the caret after the new text and calls the change function. A
/// widget that the user cannot change does nothing.
void EditableText::replace_selection(Context& ctx, std::string_view text) {
    if (!editable()) {
        return;
    }
    const usize a = std::min(anchor_, caret_);
    const usize b = std::max(anchor_, caret_);
    text_.replace(a, b - a, text);
    text_edited(ctx);
    move_caret(ctx, a + text.size(), false);
    if (on_change_) {
        on_change_(text_);
    }
}

/// Removes the text between two offsets, tells the widget, moves the caret there and calls the change function.
void EditableText::erase(Context& ctx, usize from, usize to) {
    if (!editable()) {
        return;
    }
    const usize a = std::min(from, to);
    const usize b = std::max(from, to);
    if (a == b) {
        return;
    }
    text_.erase(a, b - a);
    text_edited(ctx);
    move_caret(ctx, a, false);
    if (on_change_) {
        on_change_(text_);
    }
}

/// Starts the caret blink at the time now and paints again.
void EditableText::restart_blink(Context& ctx) {
    blink_start_ = ctx.now();
    caret_visible_ = true;
    ctx.invalidate();
}

/// Removes the composed text, tells the widget and starts the blink again.
void EditableText::drop_composition(Context& ctx) {
    clear_composition();
    composition_changed(ctx);
    restart_blink(ctx);
}

/// Clears the composed text and its caret.
void EditableText::clear_composition() noexcept {
    preedit_.clear();
    shown_.clear();
    preedit_caret_ = 0;
}

/// Sets the caret, limited to the text size, and the anchor when extend is false.
void EditableText::set_caret(usize offset, bool extend) noexcept {
    caret_ = std::min(offset, text_.size());
    if (!extend) {
        anchor_ = caret_;
    }
}

/// Gives true for an ASCII letter or digit, and for each byte of a non-ASCII character.
bool EditableText::word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || std::isalnum(u) != 0;
}

}  // namespace dc::ui
