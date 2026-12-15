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
#include <deckcast/ui/editable_text.hpp>
#include <deckcast/ui/font.hpp>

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
class TextField : public EditableText {
public:
    /// Makes a field with a text and a placeholder that shows while the text is empty.
    explicit TextField(std::string text = {}, std::string placeholder = {});

    /// Hides the text, for a password: the field shows one * for each character. A masked field does not copy or cut
    /// to the clipboard, and a word move goes to the start or the end.
    void set_masked(bool masked) noexcept { masked_ = masked; }

    /// Tells if the field hides its text.
    [[nodiscard]] bool masked() const noexcept { return masked_; }

    /// Gives the horizontal scroll of the text, in logical pixels. It changes so that the caret stays visible.
    [[nodiscard]] f32 scroll_x() const noexcept { return scroll_x_; }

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
    /// Gives the caret stop under a point, in the text without the mask.
    [[nodiscard]] usize offset_at_point(Context& ctx, Point p) const override;
    /// Gives the start of the next glyph cluster after an offset.
    [[nodiscard]] usize next_stop(Context& ctx, usize offset) const override;
    /// Gives the start of the glyph cluster before an offset.
    [[nodiscard]] usize previous_stop(Context& ctx, usize offset) const override;
    /// Gives false for a masked field: a password does not go to the clipboard.
    [[nodiscard]] bool can_copy() const noexcept override { return !masked_; }
    /// Keeps the first line of the clipboard text: a line break ends the pasted text.
    [[nodiscard]] std::string paste_text(std::string clipboard) const override;
    /// Gives the end of the next word, or the end of the text for a masked field.
    [[nodiscard]] usize next_word(usize offset) const noexcept override;
    /// Gives the start of the word before an offset, or the start of the text for a masked field.
    [[nodiscard]] usize previous_word(usize offset) const noexcept override;
    /// Selects the word at an offset, or all text for a masked field.
    void select_word_at(usize offset) override;

private:
    /// Gives the area of the text inside the box.
    [[nodiscard]] Rect text_area(const Theme& theme) const noexcept;
    /// Gives the x position of a caret stop from the start of the text.
    [[nodiscard]] static f32 x_of(const TextRun& run, usize text_size, usize offset) noexcept;
    /// Gives the caret stop nearest to an x position from the start of the text.
    [[nodiscard]] static usize offset_at(const TextRun& run, usize text_size, f32 x) noexcept;
    /// Gives the text that the field shapes: the text, or one * for each character when it is masked.
    [[nodiscard]] std::string drawn(const std::string& text) const;
    /// Gives the offset in the drawn text of a byte offset in a text.
    [[nodiscard]] usize drawn_offset(const std::string& text, usize offset) const noexcept;
    /// Gives the byte offset in a text of an offset in the drawn text.
    [[nodiscard]] usize text_offset(const std::string& text, usize drawn) const noexcept;

    mutable f32 scroll_x_{0};
    bool masked_{false};
};

}  // namespace dc::ui
