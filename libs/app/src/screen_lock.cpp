// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/screen_lock.hpp>

#include <deckcast/app/form.hpp>

#include <memory>
#include <utility>

namespace dc::app {

/// The field also takes digits from the keyboard. A wrong PIN empties it.
ui::Dialog& show_pin_dialog(ui::Root& root, std::function<std::string(const std::string&)> check) {
    auto dialog = std::make_unique<FormDialog>("Unlock the screen", 320.0F, "Unlock");
    auto& field = dialog->form().add_text("PIN", {});
    field.set_masked(true);
    auto& pad = dialog->form().emplace<ui::Grid>(3, 8.0F);
    const auto add_key = [&pad, &root](const std::string& text, std::function<void()> action) {
        pad.emplace<ui::Button>(text).on_click([&root, action = std::move(action)] {
            action();
            root.context().invalidate();
        });
    };
    for (const char digit : std::string("123456789")) {
        add_key(std::string(1, digit), [&field, digit] { field.set_text(field.text() + digit); });
    }
    add_key("Clear", [&field] { field.set_text({}); });
    add_key("0", [&field] { field.set_text(field.text() + '0'); });
    add_key("Delete", [&field] { field.set_text(field.text().substr(0, field.text().size() - 1)); });
    dialog->on_save([&field, check = std::move(check)] {
        std::string problem = check(field.text());
        if (!problem.empty()) {
            field.set_text({});
        }
        return problem;
    });
    auto& shown = ui::Dialog::show(root.context(), std::move(dialog));
    root.set_focus(&field);
    return shown;
}

/// Keeps the function.
ScreenLockPage::ScreenLockPage(bool has_pin, std::function<void(PinHash)> save_pin)
    : SettingsPage(std::string(title)), has_pin_(has_pin), save_pin_(std::move(save_pin)) {}

/// The check box shows only when there is a PIN to remove.
void ScreenLockPage::build(Form& form) {
    form.add_note(has_pin_ ? "The lock has a PIN. Type a new PIN to change it, or leave the fields empty to keep it."
                           : "Set a PIN with 4 to 12 digits. Then you can lock the screen for guests.");
    pin_ = &form.add_text("New PIN", {});
    pin_->set_masked(true);
    repeat_ = &form.add_text("New PIN again", {});
    repeat_->set_masked(true);
    if (has_pin_) {
        remove_ = &form.add_check("Remove the PIN", false);
    }
}

/// Names the first problem.
std::string ScreenLockPage::check() const {
    if (pin_->text() != repeat_->text()) {
        return "The two PINs are different.";
    }
    const bool remove = remove_ != nullptr && remove_->checked();
    if (!pin_->text().empty() && remove) {
        return "Type a new PIN or remove the PIN, but not both.";
    }
    if (!pin_->text().empty() && !valid_pin(pin_->text())) {
        return "Type a PIN with 4 to 12 digits.";
    }
    return {};
}

/// Makes the hash only for a new PIN.
void ScreenLockPage::save() {
    if (!pin_->text().empty()) {
        save_pin_(make_pin(pin_->text()));
    } else if (remove_ != nullptr && remove_->checked()) {
        save_pin_({});
    }
}

}  // namespace dc::app
