// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The dialog and the settings page for the PIN of the locked full-screen mode.

#include <functional>
#include <string>
#include <string_view>

#include <deckcast/app/pin.hpp>
#include <deckcast/app/settings_window.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

/// Opens a dialog that asks for the PIN, with buttons for the digits for a touch screen. check gives a text when the
/// dialog must stay open, or an empty text.
ui::Dialog& show_pin_dialog(ui::Root& root, std::function<std::string(const std::string&)> check);

/// The settings page to set, change or remove the PIN.
class ScreenLockPage final : public SettingsPage {
public:
    /// The name of the page.
    static constexpr std::string_view title = "Screen lock";

    /// Makes the page. save_pin gets the new PIN, or an empty one to remove it.
    ScreenLockPage(bool has_pin, std::function<void(PinHash)> save_pin);

    /// Adds two fields for the new PIN.
    void build(Form& form) override;
    /// Checks that the two fields have the same valid PIN, or that both are empty.
    [[nodiscard]] std::string check() const override;
    /// Saves the new PIN. Empty fields change nothing.
    void save() override;

private:
    bool has_pin_;
    std::function<void(PinHash)> save_pin_;
    ui::TextField* pin_{nullptr};
    ui::TextField* repeat_{nullptr};
    ui::CheckBox* remove_{nullptr};
};

}  // namespace dc::app
