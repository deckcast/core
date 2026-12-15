// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A field for several lines of text, for example the notes of a track or of a calendar event.

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/editable_text.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/text_wrap.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A field for several lines of UTF-8 text. The lines wrap at the width of the field, and the field scrolls when
/// the text is taller than the field.
///
/// The caret and the selection are byte offsets in the text, on the starts of UTF-8 characters.
///
/// Keys: as in TextField, and also: Up and Down move one line, Page Up and Page Down move one page, Home and End go
/// to the ends of the line, and with Ctrl to the ends of the text. Enter adds a line break. Ctrl+Enter calls the
/// submit function (Command on macOS).
///
/// Pointer: a click puts the caret, a drag selects, a double click selects a word, a triple click selects a
/// paragraph, and the wheel scrolls.
class TextArea : public EditableText {
public:
    /// Makes a field with a text and a placeholder that shows while the text is empty.
    explicit TextArea(std::string text = {}, std::string placeholder = {});

    /// Sets the number of lines that the field shows without a scroll. The default is 4.
    void set_rows(int rows) noexcept { rows_ = rows < 1 ? 1 : rows; }

    /// Makes the field read-only, or editable again. A read-only field shows the text, scrolls, selects and copies,
    /// but the user cannot change the text. Enter and typed characters go to the parents, for example to a dialog.
    void set_read_only(bool read_only) noexcept { read_only_ = read_only; }
    /// Tells if the field is read-only.
    [[nodiscard]] bool read_only() const noexcept { return read_only_; }

    /// Gives the wrapped lines from the last layout or change.
    [[nodiscard]] const std::vector<TextLine>& lines() const noexcept { return lines_; }
    /// Gives the index of the line that holds the caret.
    [[nodiscard]] usize caret_line() const noexcept { return line_of(caret_); }
    /// Gives the vertical scroll of the text, in logical pixels.
    [[nodiscard]] f32 scroll_y() const noexcept { return scroll_y_; }

    /// Gives the caret in window coordinates, after the composed text.
    [[nodiscard]] Rect caret_rect(Context& ctx) const override;
    /// Gives Role::text_area.
    [[nodiscard]] Role role() const noexcept override { return Role::text_area; }
    /// Gives the text for screen readers.
    [[nodiscard]] std::string accessible_value() const override { return text_; }

protected:
    /// Gives the height of the rows and the smallest width.
    [[nodiscard]] Size measure_content(Context& ctx, Size available) override;
    /// Wraps the text at the new width.
    void arrange_content(Context& ctx) override;
    /// Paints the box, the selection, the lines, the caret and the placeholder.
    void paint(Painter& painter, Context& ctx) const override;
    /// Gives the offset under a point in window coordinates.
    [[nodiscard]] usize offset_at_point(Context& ctx, Point p) const override;
    /// Gives the start of the next UTF-8 character.
    [[nodiscard]] usize next_stop(Context& ctx, usize offset) const override;
    /// Gives the start of the UTF-8 character before an offset.
    [[nodiscard]] usize previous_stop(Context& ctx, usize offset) const override;
    /// Gives false for a read-only field.
    [[nodiscard]] bool editable() const noexcept override { return !read_only_; }
    /// Removes the carriage returns: Windows line breaks become one line feed.
    [[nodiscard]] std::string paste_text(std::string clipboard) const override;
    /// Selects the paragraph at an offset, for a triple click.
    void select_block(usize offset) override;
    /// Uses Up, Down, Page Up, Page Down, Home and End, which move by lines.
    bool on_widget_key(Context& ctx, const KeyEvent& e, bool shift, bool command) override;
    /// Adds a line break, or calls the submit function with Ctrl+Enter. A read-only field does not use Enter.
    bool on_enter(Context& ctx, bool command) override;
    /// Scrolls the text with the wheel.
    bool on_wheel(Context& ctx, const PointerEvent& e) override;
    /// Moves the caret, scrolls to it and forgets the x position of Up and Down.
    void move_caret(Context& ctx, usize offset, bool extend) override;
    /// Wraps the new text at the next layout.
    void text_replaced() override;
    /// Wraps the changed text again.
    void text_edited(Context& ctx) override;
    /// Wraps the text with the composed text, and scrolls to the caret.
    void composition_changed(Context& ctx) override;

private:
    /// Gives the area of the text inside the box.
    [[nodiscard]] Rect text_area() const noexcept;
    /// Wraps the text again at the width of the text area.
    void rewrap(Context& ctx);
    /// Gives the index of the line that holds an offset.
    [[nodiscard]] usize line_of(usize offset) const noexcept;
    /// Gives the x position of an offset in its line, from the left of the line.
    [[nodiscard]] f32 x_in_line(Context& ctx, usize line, usize offset) const;
    /// Gives the offset in a line that is nearest to an x position from the left of the line.
    [[nodiscard]] usize offset_in_line(Context& ctx, usize line, f32 x) const;
    /// Gives the start of the next UTF-8 character after an offset.
    [[nodiscard]] usize next_char(usize offset) const noexcept;
    /// Gives the start of the UTF-8 character before an offset.
    [[nodiscard]] usize previous_char(usize offset) const noexcept;
    /// Moves the caret up or down by a number of lines, at the same x position.
    void move_lines(Context& ctx, int delta, bool extend);
    /// Moves the caret. With extend, the anchor stays. keep_x keeps the x position for Up and Down.
    void move_caret(Context& ctx, usize offset, bool extend, bool keep_x);
    /// Scrolls so that the caret line is in view.
    void reveal_caret(Context& ctx);
    /// Gives the largest scroll value.
    [[nodiscard]] f32 max_scroll(const Theme& theme) const noexcept;

    std::vector<TextLine> lines_;
    f32 goal_x_{-1};
    f32 wrap_width_{-1};
    f32 scroll_y_{0};
    int rows_{4};
    bool read_only_{false};
    bool reveal_pending_{true};
};

}  // namespace dc::ui
