// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A column of labelled fields, and dialogs with Save and Cancel around it.

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

/// A column of fields. Each field has its label on the left, and all fields start at the same place.
class Form final : public ui::Stack {
public:
    /// Makes an empty form with the width of the labels, in logical pixels.
    explicit Form(f32 label_width = 120.0F);

    /// Adds a title above a group of fields.
    void add_heading(std::string text);
    /// Adds a help text. It can have more than one line.
    ui::Label& add_note(std::string text);
    /// Adds a check box with its text on the right.
    ui::CheckBox& add_check(std::string text, bool checked);
    /// Adds a text field. The hint shows while the field is empty.
    ui::TextField& add_text(std::string label, std::string value, std::string hint = {});
    /// Adds a list of options, of which the user selects one.
    ui::Dropdown& add_choice(std::string label, std::vector<std::string> options, usize selected);
    /// Adds any widget with a label. The widget takes the free width.
    template <class W, class... A>
    W& add_field(std::string label, A&&... arguments) {
        auto widget = std::make_unique<W>(std::forward<A>(arguments)...);
        W& out = *widget;
        add_row(std::move(label), std::move(widget));
        return out;
    }

private:
    /// Adds a row with a label and a widget.
    void add_row(std::string label, std::unique_ptr<ui::Widget> widget);

    f32 label_width_;
};

/// The base class of a dialog with Cancel and Save. Save calls save(). When save() finds a problem, the dialog stays
/// open and shows the problem, so that the user does not lose the input.
class SaveDialog : public ui::Dialog {
public:
    /// Gives the problem on the screen, or an empty text.
    [[nodiscard]] const std::string& problem() const noexcept { return problem_; }
    /// Shows a problem above the content, for example when a dialog opens again after a save on a worker thread failed.
    void show_problem(std::string problem);

protected:
    /// Makes the dialog with its title, its width in logical pixels and the text of the Save button.
    SaveDialog(std::string title, f32 width, std::string save_label);

    /// Saves the input. Gives a text for the user when the input has a problem, or an empty text to close the dialog.
    virtual std::string save() = 0;
    /// Gives the column for the content. The problem shows at its top.
    [[nodiscard]] ui::Stack& content() const noexcept { return *content_; }

private:
    /// Calls save and shows the problem. Gives true when the dialog can close.
    bool try_save();

    ui::Stack* content_;
    ui::Notice* notice_;
    std::string problem_;
};

/// A dialog with one form.
class FormDialog final : public SaveDialog {
public:
    /// Saves the form. It gives a text for the user when the input has a problem, or an empty text.
    using Save = std::function<std::string()>;

    /// Makes the dialog with an empty form.
    explicit FormDialog(std::string title, f32 width = 520.0F, std::string save_label = "Save");

    /// Gives the form. Add the fields before the dialog shows.
    [[nodiscard]] Form& form() const noexcept { return *form_; }
    /// Sets the function that saves the form.
    void on_save(Save save) { save_ = std::move(save); }
    /// Adds the button "Remove" on the left. It closes the dialog and calls the function.
    void on_remove(std::function<void()> remove);

protected:
    /// Calls the function of on_save.
    std::string save() override { return save_ ? save_() : std::string(); }

private:
    Form* form_;
    Save save_;
};

}  // namespace dc::app
