// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The settings window: its base class for pages, and the pages that all programs have.

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <deckcast/app/appearance.hpp>
#include <deckcast/app/command.hpp>
#include <deckcast/app/form.hpp>
#include <deckcast/app/hot_key.hpp>
#include <deckcast/app/main_window.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

/// The base class of one page of the settings window. A kit or a program derives a class for each of its pages. The
/// page lives as long as the window shows.
class SettingsPage {
public:
    SettingsPage(const SettingsPage&) = delete;
    SettingsPage& operator=(const SettingsPage&) = delete;
    SettingsPage(SettingsPage&&) = delete;
    SettingsPage& operator=(SettingsPage&&) = delete;
    /// Frees the page.
    virtual ~SettingsPage() = default;

    /// Gives the name in the list of pages.
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /// Adds the fields with the present values. The form lives as long as the page.
    virtual void build(Form& form) = 0;
    /// Gives a text for the user when the input has a problem, or an empty text. No page saves until all pages agree.
    [[nodiscard]] virtual std::string check() const { return {}; }
    /// Saves the input and uses it at once.
    virtual void save() = 0;

protected:
    /// Makes the page with its name.
    explicit SettingsPage(std::string name) : name_(std::move(name)) {}

private:
    std::string name_;
};

/// The settings window: a list of pages on the left and one page on the right. Save checks and saves all pages.
class SettingsDialog final : public SaveDialog {
public:
    /// Makes the window with its pages. height is the height of the pages, in logical pixels.
    explicit SettingsDialog(SettingsPages pages, f32 height = 400.0F);

    /// Opens the window in a root, at the page with the name, or at the first page.
    static SettingsDialog& show(ui::Root& root, SettingsPages pages, std::string_view page = {});

    /// Shows a page. Does nothing when there is no such page.
    void show_page(usize index);
    /// Gives the page on the screen.
    [[nodiscard]] usize current_page() const noexcept { return stack_->current(); }

protected:
    /// Checks all pages, then saves them. It shows the page that has a problem.
    std::string save() override;

private:
    SettingsPages pages_;
    PageStack* stack_;
    std::vector<ui::ToggleButton*> tabs_;
};

/// The page for the mode, the accent and the size.
class AppearancePage final : public SettingsPage {
public:
    /// Makes the page. own is the product of the program, and save_look gets the choices.
    AppearancePage(Appearance look, ui::Product own, std::function<void(const Appearance&)> save_look);

    /// Adds the three lists.
    void build(Form& form) override;
    /// Gives the choices to the program.
    void save() override;

private:
    Appearance look_;
    ui::Product own_;
    std::function<void(const Appearance&)> save_look_;
    std::vector<u32> sizes_;
    ui::Dropdown* mode_{nullptr};
    ui::Dropdown* accent_{nullptr};
    ui::Dropdown* size_{nullptr};
};

/// A field that shows a hot key. A click, Space or Enter starts the input, and the next key becomes the hot key.
/// Backspace removes the hot key. Esc and Tab stop the input.
class HotKeyField final : public ui::Pressable {
public:
    /// Makes the field with a hot key. It can be empty.
    explicit HotKeyField(HotKey hot_key = {}) : hot_key_(hot_key) {}

    /// Gives the hot key.
    [[nodiscard]] HotKey hot_key() const noexcept { return hot_key_; }
    /// Sets the hot key.
    void set_hot_key(HotKey hot_key) noexcept { hot_key_ = hot_key; }
    /// Sets the function to call when the user changes the hot key.
    void on_change(std::function<void()> fn) { on_change_ = std::move(fn); }
    /// Tells if the field waits for a key.
    [[nodiscard]] bool waiting() const noexcept { return waiting_ && focused(); }

    /// Gives Role::button.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::button; }
    /// Gives the hot key for screen readers.
    [[nodiscard]] std::string accessible_value() const override { return text(); }

protected:
    /// Starts to wait for a key.
    void activate(ui::Context& ctx) override;
    /// Takes the next key.
    bool on_key(ui::Context& ctx, const ui::KeyEvent& event) override;
    /// Gives the height of a text field.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the box and the hot key.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;

private:
    /// Gives the text in the field.
    [[nodiscard]] std::string text() const;

    HotKey hot_key_;
    bool waiting_{false};
    std::function<void()> on_change_;
};

/// The page for the hot keys. It shows the commands of the menus, in the order of the menus.
class HotKeysPage final : public SettingsPage {
public:
    /// Makes the page. The table and the menus must live longer than the page. save_keys gets the hot key of each
    /// command on the page.
    HotKeysPage(const CommandTable& commands, const std::vector<CommandMenu>& menus,
                std::function<void(const HotKeys&)> save_keys);

    /// Adds a field for each command.
    void build(Form& form) override;
    /// Finds two commands with the same hot key.
    [[nodiscard]] std::string check() const override;
    /// Gives the hot keys to the program.
    void save() override;
    /// Puts the default hot keys in all fields.
    void reset();

private:
    /// One command on the page.
    struct Row {
        std::string id;
        std::string label;
        HotKeyField* field;
    };

    /// Adds the commands of a menu. path is the text of the submenus above them.
    void add_items(Form& form, const std::vector<CommandMenuItem>& items, const std::string& path);

    const CommandTable& commands_;
    const std::vector<CommandMenu>& menus_;
    std::function<void(const HotKeys&)> save_keys_;
    std::vector<Row> rows_;
};

}  // namespace dc::app
