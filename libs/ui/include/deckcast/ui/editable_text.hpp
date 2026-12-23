// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the text fields: the text, the caret and the selection, the composed text of an input method,
/// the caret blink, and the keys and pointer actions that all text fields share. TextField (one line) and TextArea
/// (many lines) derive from it and give the layout, the paint and the rules that are different.

#include <functional>
#include <string>
#include <string_view>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A widget that edits UTF-8 text. The caret and the selection are byte offsets in the text.
///
/// Keys: Left and Right move the caret, with Shift they select, and with Ctrl (Option on macOS) they move by word.
/// Home and End go to the start and the end. Backspace and Delete remove a character, or a word with Ctrl. Ctrl+A
/// selects all, and Ctrl+C, Ctrl+X and Ctrl+V use the clipboard (Command on macOS).
///
/// Pointer: a click puts the caret, a drag selects, a double click selects a word, and a triple click selects
/// a block (see select_block()).
class EditableText : public Widget {
public:
    /// Gives the text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    /// Replaces the text and puts the caret at the end. It does not call the change function.
    void set_text(std::string text);

    /// Gives the placeholder that shows while the text is empty.
    [[nodiscard]] const std::string& placeholder() const noexcept { return placeholder_; }

    /// Changes the placeholder.
    void set_placeholder(std::string placeholder) { placeholder_ = std::move(placeholder); }

    /// Sets the function that gets the new text after each change by the user.
    void on_change(std::function<void(const std::string&)> fn) { on_change_ = std::move(fn); }

    /// Sets the function that gets the text when the user submits it (see on_enter()).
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

    /// Gives the text that an input method composes, or an empty text.
    [[nodiscard]] const std::string& composition() const noexcept { return preedit_; }

    /// Gives true: the widget takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }

    /// Gives true when the user can change the text: then the widget takes text and the input method.
    [[nodiscard]] bool takes_text() const noexcept override { return editable(); }

protected:
    /// Makes the widget with a text and a placeholder, and puts the caret at the end of the text.
    EditableText(std::string text, std::string placeholder);

    // --- The rules that a derived widget gives -----------------------------------------------------------------

    /// Gives the caret stop nearest to a point in window coordinates.
    [[nodiscard]] virtual usize offset_at_point(Context& ctx, Point p) const = 0;

    /// Gives the next caret stop after an offset.
    [[nodiscard]] virtual usize next_stop(Context& ctx, usize offset) const = 0;

    /// Gives the caret stop before an offset.
    [[nodiscard]] virtual usize previous_stop(Context& ctx, usize offset) const = 0;

    /// Tells if the user can change the text. The default is true.
    [[nodiscard]] virtual bool editable() const noexcept;

    /// Tells if Ctrl+C and Ctrl+X can put the selection on the clipboard. The default is true.
    [[nodiscard]] virtual bool can_copy() const noexcept;

    /// Changes the text from the clipboard before it is pasted. The default keeps it.
    [[nodiscard]] virtual std::string paste_text(std::string clipboard) const;

    /// Gives the end of the next word after an offset. The default skips the spaces and marks, then the word.
    [[nodiscard]] virtual usize next_word(usize offset) const noexcept;

    /// Gives the start of the word before an offset. The default skips the spaces and marks, then the word.
    [[nodiscard]] virtual usize previous_word(usize offset) const noexcept;

    /// Selects the word at an offset, for a double click.
    virtual void select_word_at(usize offset);

    /// Selects the block at an offset, for a triple click. The default selects all text.
    virtual void select_block(usize offset);

    /// Uses a key before the shared keys, for example Up and Down. It gives true when it used the key. The default
    /// uses no key.
    virtual bool on_widget_key(Context& ctx, const KeyEvent& e, bool shift, bool command);

    /// Uses Enter. It gives true when it used the key. The default calls the submit function, and
    /// does not use the key when there is none, so that Enter clicks the accept button of a dialog.
    virtual bool on_enter(Context& ctx, bool command);

    /// Uses the wheel. The default does not use it.
    virtual bool on_wheel(Context& ctx, const PointerEvent& e);

    /// Moves the caret to an offset. With extend, the anchor stays, so the selection grows or shrinks. The default
    /// moves the caret and starts the blink again. A derived widget also scrolls to the caret.
    virtual void move_caret(Context& ctx, usize offset, bool extend);

    /// Tells the widget that set_text() replaced the text. The default does nothing.
    virtual void text_replaced();

    /// Tells the widget that the user changed the text, before the caret moves. The default does nothing.
    virtual void text_edited(Context& ctx);

    /// Tells the widget that the composed text changed or ended. The default does nothing.
    virtual void composition_changed(Context& ctx);

    // --- The shared behavior ----------------------------------------------------------------------------------

    /// Puts the caret and selects with the pointer.
    bool on_pointer(Context& ctx, const PointerEvent& e) override;
    /// Edits the text and moves the caret. Keys that the widget does not use go to its parents.
    bool on_key(Context& ctx, const KeyEvent& e) override;
    /// Blinks the caret while the widget has the focus.
    bool on_tick(Context& ctx) override;
    /// Shows the text that an input method composes at the caret.
    bool on_composition(Context& ctx, const CompositionEvent& e) override;

    /// Replaces the selection with text, puts the caret after it and calls the change function.
    void replace_selection(Context& ctx, std::string_view text);
    /// Removes the text between two offsets, puts the caret there and calls the change function.
    void erase(Context& ctx, usize from, usize to);
    /// Starts the caret blink again, so that the caret shows at once after a change.
    void restart_blink(Context& ctx);
    /// Removes the composed text, tells the widget and starts the blink again.
    void drop_composition(Context& ctx);
    /// Removes the composed text without a context.
    void clear_composition() noexcept;
    /// Sets the caret, and the anchor too when extend is false. It does not paint.
    void set_caret(usize offset, bool extend) noexcept;
    /// Gives the text as the widget shows it: the composed text is at the caret.
    [[nodiscard]] const std::string& shown() const noexcept { return preedit_.empty() ? text_ : shown_; }
    /// Gives the caret in the shown text.
    [[nodiscard]] usize shown_caret() const noexcept { return caret_ + preedit_caret_; }

    /// Tells if a byte is part of a word: an ASCII letter or digit, or a byte of a non-ASCII character.
    [[nodiscard]] static bool word_byte(char c) noexcept;

    std::string text_;         ///< The text.
    std::string placeholder_;  ///< The text that shows while the text is empty.
    std::string preedit_;      ///< The text that an input method composes.
    std::string shown_;        ///< The text with the composed text at the caret, while there is composed text.
    usize preedit_caret_{0};   ///< The caret in the composed text.
    std::function<void(const std::string&)> on_change_;  ///< The change function.
    std::function<void(const std::string&)> on_submit_;  ///< The submit function.
    usize caret_{0};                                     ///< The caret.
    usize anchor_{0};                                    ///< The other end of the selection.
    f64 blink_start_{0};                                 ///< The time of the last blink start.
    bool caret_visible_{true};                           ///< True while the caret shows.
    bool dragging_{false};                               ///< True while a drag selects.
};

}  // namespace dc::ui
