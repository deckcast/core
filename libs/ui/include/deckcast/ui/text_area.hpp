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
class TextArea : public Widget {
public:
    /// Makes a field with a text and a placeholder that shows while the text is empty.
    explicit TextArea(std::string text = {}, std::string placeholder = {});

    /// Gives the text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    /// Replaces the text and puts the caret at the end. It does not call the change function.
    void set_text(std::string text);

    /// Sets the number of lines that the field shows without a scroll. The default is 4.
    void set_rows(int rows) noexcept { rows_ = rows < 1 ? 1 : rows; }

    /// Makes the field read-only, or editable again. A read-only field shows the text, scrolls, selects and copies,
    /// but the user cannot change the text. Enter and typed characters go to the parents, for example to a dialog.
    void set_read_only(bool read_only) noexcept { read_only_ = read_only; }
    /// Tells if the field is read-only.
    [[nodiscard]] bool read_only() const noexcept { return read_only_; }

    /// Sets the function that gets the new text after each change by the user.
    void on_change(std::function<void(const std::string&)> fn) { on_change_ = std::move(fn); }
    /// Sets the function that gets the text when the user presses Ctrl+Enter.
    void on_submit(std::function<void(const std::string&)> fn) { on_submit_ = std::move(fn); }

    /// Gives the caret position, a byte offset in the text.
    [[nodiscard]] std::size_t caret() const noexcept { return caret_; }
    /// Gives the other end of the selection. It is the caret position when nothing is selected.
    [[nodiscard]] std::size_t anchor() const noexcept { return anchor_; }
    /// Selects the text from anchor to caret. Values past the end go to the end.
    void select(std::size_t anchor, std::size_t caret) noexcept;
    /// Gives the selected text.
    [[nodiscard]] std::string selected_text() const;

    /// Gives the wrapped lines from the last layout or change.
    [[nodiscard]] const std::vector<TextLine>& lines() const noexcept { return lines_; }
    /// Gives the index of the line that holds the caret.
    [[nodiscard]] std::size_t caret_line() const noexcept { return line_of(caret_); }
    /// Gives the vertical scroll of the text, in logical pixels.
    [[nodiscard]] float scroll_y() const noexcept { return scroll_y_; }

    /// Gives the text that an input method composes, or an empty text.
    [[nodiscard]] const std::string& composition() const noexcept { return preedit_; }

    /// Gives true: the field takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives true when the field is not read-only: then it takes text and the input method.
    [[nodiscard]] bool takes_text() const noexcept override { return !read_only_; }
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
    /// Puts the caret, selects with the pointer and scrolls with the wheel.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Edits the text and moves the caret.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Blinks the caret while the field has the focus.
    bool on_tick(Context& ctx) override;
    /// Shows the text that an input method composes at the caret.
    bool on_composition(Context& ctx, const CompositionEvent& event) override;

private:
    /// Gives the area of the text inside the box.
    [[nodiscard]] Rect text_area() const noexcept;
    /// Wraps the text again at the width of the text area.
    void rewrap(Context& ctx);
    /// Gives the index of the line that holds an offset.
    [[nodiscard]] std::size_t line_of(std::size_t offset) const noexcept;
    /// Gives the x position of an offset in its line, from the left of the line.
    [[nodiscard]] float x_in_line(Context& ctx, std::size_t line, std::size_t offset) const;
    /// Gives the offset in a line that is nearest to an x position from the left of the line.
    [[nodiscard]] std::size_t offset_in_line(Context& ctx, std::size_t line, float x) const;
    /// Gives the offset under a point in window coordinates.
    [[nodiscard]] std::size_t offset_at(Context& ctx, Point p) const;
    /// Gives the start of the next UTF-8 character after an offset.
    [[nodiscard]] std::size_t next_char(std::size_t offset) const noexcept;
    /// Gives the start of the UTF-8 character before an offset.
    [[nodiscard]] std::size_t previous_char(std::size_t offset) const noexcept;
    /// Gives the end of the next word after an offset.
    [[nodiscard]] std::size_t next_word(std::size_t offset) const noexcept;
    /// Gives the start of the word before an offset.
    [[nodiscard]] std::size_t previous_word(std::size_t offset) const noexcept;
    /// Moves the caret up or down by a number of lines, at the same x position.
    void move_lines(Context& ctx, int delta, bool extend);
    /// Moves the caret. With extend, the anchor stays. keep_x keeps the x position for Up and Down.
    void move_caret(Context& ctx, std::size_t offset, bool extend, bool keep_x = false);
    /// Replaces the selection with text and calls the change function.
    void replace_selection(Context& ctx, std::string_view text);
    /// Removes the text between two offsets and calls the change function.
    void erase(Context& ctx, std::size_t from, std::size_t to);
    /// Scrolls so that the caret line is in view.
    void reveal_caret(Context& ctx);
    /// Gives the largest scroll value.
    [[nodiscard]] float max_scroll(const Theme& theme) const noexcept;
    /// Starts the caret blink again.
    void restart_blink(Context& ctx);
    /// Gives the text as the field shows it: the composed text is at the caret.
    [[nodiscard]] const std::string& shown() const noexcept { return preedit_.empty() ? text_ : shown_; }
    /// Gives the caret in the shown text.
    [[nodiscard]] std::size_t shown_caret() const noexcept { return caret_ + preedit_caret_; }
    /// Removes the composed text and wraps the text again.
    void drop_composition(Context& ctx);

    std::string text_;
    std::string placeholder_;
    std::string preedit_;
    std::string shown_;
    std::vector<TextLine> lines_;
    std::size_t preedit_caret_{0};
    std::function<void(const std::string&)> on_change_;
    std::function<void(const std::string&)> on_submit_;
    std::size_t caret_{0};
    std::size_t anchor_{0};
    float goal_x_{-1};
    float wrap_width_{-1};
    float scroll_y_{0};
    double blink_start_{0};
    int rows_{4};
    bool caret_visible_{true};
    bool dragging_{false};
    bool read_only_{false};
    bool reveal_pending_{true};
};

}  // namespace dc::ui
