// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A field for one line of text, for example a search field or a track title.

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A field for one line of UTF-8 text.
///
/// The caret and the selection are byte offsets in the text. They stop only at the starts of the glyph clusters that
/// HarfBuzz gives, so a caret is never inside a multi-byte character or a combined character.
///
/// Keys: the arrow keys, Home and End move the caret, with Shift they select, and with Ctrl (Option on macOS) the
/// arrow keys move by word. Backspace and Delete remove a character, or a word with Ctrl. Ctrl+A selects all, and
/// Ctrl+C, Ctrl+X and Ctrl+V use the clipboard (Command on macOS). Enter calls the submit function.
///
/// Pointer: a click puts the caret, a drag selects, a double click selects a word and a triple click selects all.
class TextField : public Widget {
public:
    /// Makes a field with a text and a placeholder that shows while the text is empty.
    explicit TextField(std::string text = {}, std::string placeholder = {});

    /// Gives the text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    /// Replaces the text and puts the caret at the end. It does not call the change function.
    void set_text(std::string text);

    /// Gives the placeholder.
    [[nodiscard]] const std::string& placeholder() const noexcept { return placeholder_; }

    /// Changes the placeholder.
    void set_placeholder(std::string placeholder) { placeholder_ = std::move(placeholder); }

    /// Hides the text, for a password: the field shows one * for each character. A masked field does not copy or cut
    /// to the clipboard, and a word move goes to the start or the end.
    void set_masked(bool masked) noexcept { masked_ = masked; }

    /// Tells if the field hides its text.
    [[nodiscard]] bool masked() const noexcept { return masked_; }

    /// Sets the function that gets the new text after each change by the user.
    void on_change(std::function<void(const std::string&)> fn) { on_change_ = std::move(fn); }

    /// Sets the function that gets the text when the user presses Enter.
    void on_submit(std::function<void(const std::string&)> fn) { on_submit_ = std::move(fn); }

    /// Gives the caret position, a byte offset in the text.
    [[nodiscard]] usize caret() const noexcept { return caret_; }

    /// Gives the other end of the selection. It is the caret position when nothing is selected.
    [[nodiscard]] usize anchor() const noexcept { return anchor_; }

    /// Selects the text from anchor to caret. Values past the end go to the end.
    void select(usize anchor, usize caret) noexcept;

    /// Selects all text.
    void select_all() noexcept { select(0, text_.size()); }

    /// Gives the selected text.
    [[nodiscard]] std::string selected_text() const;

    /// Gives the horizontal scroll of the text, in logical pixels. It changes so that the caret stays visible.
    [[nodiscard]] f32 scroll_x() const noexcept { return scroll_x_; }

    /// Gives the text that an input method composes, or an empty text.
    [[nodiscard]] const std::string& composition() const noexcept { return preedit_; }

    /// Gives true: the field takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }

    /// Gives true: the field takes text and the input method.
    [[nodiscard]] bool takes_text() const noexcept override { return true; }

    /// Gives the caret in window coordinates, after the composed text.
    [[nodiscard]] Rect caret_rect(Context& ctx) const override;

    /// Gives Role::text_field.
    [[nodiscard]] Role role() const noexcept override { return Role::text_field; }

    /// Gives the text for screen readers. A masked field gives one * for each character.
    [[nodiscard]] std::string accessible_value() const override;

    /// Gives the style of the text: the body size and the regular weight of the theme.
    [[nodiscard]] static TextStyle style(const Theme& theme) noexcept;

protected:
    /// Gives the height of the theme fields, and a width for the placeholder.
    [[nodiscard]] Size measure_content(Context& ctx, Size available) override;
    /// Paints the box, the selection, the text and the caret.
    void paint(Painter& painter, Context& ctx) const override;
    /// Puts the caret and selects with the pointer.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Edits the text and moves the caret.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Blinks the caret while the field has the focus.
    bool on_tick(Context& ctx) override;
    /// Shows the text that an input method composes at the caret.
    bool on_composition(Context& ctx, const CompositionEvent& event) override;

private:
    /// Gives the area of the text inside the box.
    [[nodiscard]] Rect text_area(const Theme& theme) const noexcept;
    /// Gives the x position of a caret stop from the start of the text.
    [[nodiscard]] static f32 x_of(const TextRun& run, usize text_size, usize offset) noexcept;
    /// Gives the caret stop nearest to an x position from the start of the text.
    [[nodiscard]] static usize offset_at(const TextRun& run, usize text_size, f32 x) noexcept;
    /// Gives the next caret stop after an offset.
    [[nodiscard]] usize next_stop(Context& ctx, usize offset) const;
    /// Gives the caret stop before an offset.
    [[nodiscard]] usize previous_stop(Context& ctx, usize offset) const;
    /// Gives the end of the next word after an offset.
    [[nodiscard]] usize next_word(usize offset) const noexcept;
    /// Gives the start of the word before an offset.
    [[nodiscard]] usize previous_word(usize offset) const noexcept;
    /// Moves the caret. With extend, the anchor stays, so the selection grows or shrinks.
    void move_caret(Context& ctx, usize offset, bool extend);
    /// Replaces the selection with text and calls the change function.
    void replace_selection(Context& ctx, std::string_view text);
    /// Removes the text between two offsets and calls the change function.
    void erase(Context& ctx, usize from, usize to);
    /// Starts the caret blink again, so that the caret shows at once after a change.
    void restart_blink(Context& ctx);
    /// Gives the text as the field shows it: the composed text is at the caret.
    [[nodiscard]] const std::string& shown() const noexcept { return preedit_.empty() ? text_ : shown_; }
    /// Removes the composed text.
    void drop_composition() noexcept;
    /// Gives the text that the field shapes: the text, or one * for each character when it is masked.
    [[nodiscard]] std::string drawn(const std::string& text) const;
    /// Gives the offset in the drawn text of a byte offset in a text.
    [[nodiscard]] usize drawn_offset(const std::string& text, usize offset) const noexcept;
    /// Gives the byte offset in a text of an offset in the drawn text.
    [[nodiscard]] usize text_offset(const std::string& text, usize drawn) const noexcept;

    std::string preedit_;
    std::string shown_;
    usize preedit_caret_{0};

    std::string text_;
    std::string placeholder_;
    std::function<void(const std::string&)> on_change_;
    std::function<void(const std::string&)> on_submit_;
    usize caret_{0};
    usize anchor_{0};
    mutable f32 scroll_x_{0};
    f64 blink_start_{0};
    bool caret_visible_{true};
    bool dragging_{false};
    bool masked_{false};
};

}  // namespace dc::ui
