// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/form.hpp>

#include <deckcast/app/page.hpp>

namespace dc::app {

/// Stretches the rows to the full width.
Form::Form(f32 label_width) : ui::Stack(ui::Axis::vertical, 8.0F), label_width_(label_width) {
    set_align(ui::Align::stretch);
}

/// Uses the heading style.
void Form::add_heading(std::string text) {
    emplace<ui::Label>(std::move(text), ui::TextRole::heading);
}

/// Uses the caption style with line breaks.
ui::Label& Form::add_note(std::string text) {
    auto& note = emplace<ui::Label>(std::move(text), ui::TextRole::caption);
    note.set_wrap(true);
    return note;
}

/// A check box has its own text, so it needs no label.
ui::CheckBox& Form::add_check(std::string text, bool checked) {
    return emplace<ui::CheckBox>(std::move(text), checked);
}

/// Adds the field in a row.
ui::TextField& Form::add_text(std::string label, std::string value, std::string hint) {
    return add_field<ui::TextField>(std::move(label), std::move(value), std::move(hint));
}

/// Adds the list in a row.
ui::Dropdown& Form::add_choice(std::string label, std::vector<std::string> options, usize selected) {
    return add_field<ui::Dropdown>(std::move(label), std::move(options), selected);
}

/// The label is also the name of the widget for screen readers.
void Form::add_row(std::string label, std::unique_ptr<ui::Widget> widget) {
    widget->set_accessible_name(label);
    widget->set_flex(1);
    auto& row = emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    row.set_align(ui::Align::center);
    row.emplace<ui::Label>(std::move(label), ui::TextRole::caption).set_fixed_size({label_width_, 0});
    row.add(std::move(widget));
}

/// Makes the column with a hidden notice, then the two buttons.
SaveDialog::SaveDialog(std::string title, f32 width, std::string save_label) : ui::Dialog(std::move(title), width) {
    content_ = &set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0F));
    content_->set_align(ui::Align::stretch);
    notice_ = &content_->emplace<ui::Notice>(ui::NoticeKind::error, "");
    notice_->set_visible(false);
    add_button("Cancel", {}, ui::DialogButton::cancel);
    add_checked_button(std::move(save_label), [this] { return try_save(); }, ui::DialogButton::accept);
}

/// Closes the dialog only without a problem.
bool SaveDialog::try_save() {
    show_problem(save());
    return problem_.empty();
}

/// The notice changes the height of the content, so the root needs a new layout.
void SaveDialog::show_problem(std::string problem) {
    problem_ = std::move(problem);
    if (problem_.empty()) {
        return;
    }
    notice_->set_text(problem_);
    notice_->set_visible(true);
    if (root() != nullptr) {
        relayout(*root());
    }
}

/// Puts the form in the content.
FormDialog::FormDialog(std::string title, f32 width, std::string save_label)
    : SaveDialog(std::move(title), width, std::move(save_label)), form_(&content().emplace<Form>()) {}

/// A copy of the function runs, because close() can free the dialog.
void FormDialog::on_remove(std::function<void()> remove) {
    add_left_button("Remove", [this, remove = std::move(remove)] {
        const auto action = remove;
        close();
        action();
    });
}

}  // namespace dc::app
