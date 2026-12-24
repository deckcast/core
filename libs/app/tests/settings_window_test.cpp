// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the settings window and its pages.

#include <deckcast/app/settings_window.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "widget_finder.hpp"

namespace dc::app {
namespace {

/// Sends a key with modifiers to the root.
void press(ui::Root& root, const char* text) {
    const HotKey key = parse_hot_key(text).value();
    ui::KeyEvent e;
    e.key = key.key;
    e.character = key.character;
    e.modifiers = key.modifiers;
    (void)root.dispatch(e);
}

/// A page with one text that must not be empty.
class NamePage final : public SettingsPage {
public:
    /// Keeps the place of the saved text.
    NamePage(std::string name, std::string& value) : SettingsPage(std::move(name)), value_(value) {}
    /// Adds the field.
    void build(Form& form) override { field = &form.add_text("Name", value_); }
    /// Checks the field.
    [[nodiscard]] std::string check() const override { return field->text().empty() ? "Type a name." : ""; }
    /// Copies the field.
    void save() override { value_ = field->text(); }

    ui::TextField* field{nullptr};

private:
    std::string& value_;
};

/// Checks that no page saves while one page has a problem, and that the window shows that page.
TEST(SettingsDialog, SavesAllPagesOrNone) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    root.set_content(std::make_unique<ui::Stack>());
    root.layout({900, 600});
    std::string a = "a";
    std::string b = "b";
    SettingsPages pages;
    pages.push_back(std::make_unique<NamePage>("First", a));
    pages.push_back(std::make_unique<NamePage>("Second", b));
    auto& first = dynamic_cast<NamePage&>(*pages[0]);
    auto& second = dynamic_cast<NamePage&>(*pages[1]);
    auto& dialog = SettingsDialog::show(root, std::move(pages), "Second");
    EXPECT_EQ(dialog.current_page(), 1U);
    dialog.show_page(0);
    first.field->set_text("new a");
    second.field->set_text("");
    root.layout({900, 600});
    click_button(root, dialog, "Save");
    ASSERT_EQ(root.popup_count(), 1U);
    EXPECT_EQ(dialog.current_page(), 1U);
    EXPECT_EQ(dialog.problem(), "Type a name.");
    EXPECT_EQ(a, "a");
    second.field->set_text("new b");
    root.layout({900, 600});
    click_button(root, dialog, "Save");
    EXPECT_EQ(root.popup_count(), 0U);
    EXPECT_EQ(a, "new a");
    EXPECT_EQ(b, "new b");
}

/// Checks that the page gives the choices, and keeps a size that is not in its list.
TEST(AppearancePage, GivesTheChoices) {
    std::optional<Appearance> saved;
    const Appearance look{.mode = ui::Mode::light, .accent = ui::Product::dub, .size_percent = 115};
    AppearancePage page(look, ui::Product::air, [&](const Appearance& l) { saved = l; });
    Form form;
    page.build(form);
    page.save();
    EXPECT_EQ(saved, look);
    auto* mode = find_widget<ui::Dropdown>(form);
    ASSERT_NE(mode, nullptr);
    mode->set_selected(0);
    page.save();
    EXPECT_EQ(saved->mode, ui::Mode::dark);
}

/// Checks the keys that the field takes, and the keys that stop the input.
TEST(HotKeyField, TakesTheNextKey) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    auto& field = root.set_content(std::make_unique<HotKeyField>(parse_hot_key("Ctrl+O").value()));
    root.layout({200, 40});
    root.set_focus(&field);
    press(root, "Ctrl+K");  // The field does not wait yet.
    EXPECT_EQ(field.accessible_value(), "Ctrl+O");
    press(root, "Enter");
    EXPECT_TRUE(field.waiting());
    ui::KeyEvent modifier;
    modifier.modifiers = ui::mod_control;
    (void)root.dispatch(modifier);
    EXPECT_TRUE(field.waiting());
    press(root, "Ctrl+K");
    EXPECT_FALSE(field.waiting());
    EXPECT_EQ(field.accessible_value(), "Ctrl+K");
    press(root, "Space");
    press(root, "Esc");
    EXPECT_FALSE(field.waiting());
    EXPECT_EQ(field.accessible_value(), "Ctrl+K");
    press(root, "Space");
    press(root, "Backspace");
    EXPECT_TRUE(field.hot_key().empty());
    EXPECT_EQ(field.accessible_value(), "None");
}

/// Checks that the page finds a double hot key, and gives the keys of all commands of the menus.
TEST(HotKeysPage, ChecksAndSaves) {
    const CommandTable table{{.id = "a", .label = "Open", .hot_key = "Ctrl+O", .action = [] {}},
                             {.id = "b", .label = "Close", .hot_key = "Ctrl+W", .action = [] {}},
                             {.id = "c", .label = "Hidden", .action = [] {}}};
    const std::vector<CommandMenu> menus{{"File", {"a", "-", {"More", {"b", "a"}}}}};
    HotKeys saved;
    HotKeysPage page(table, menus, [&](const HotKeys& keys) { saved = keys; });
    Form form;
    page.build(form);
    auto* first = find_widget<HotKeyField>(form);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->accessible_name(), "Open");
    EXPECT_EQ(page.check(), "");
    first->set_hot_key(parse_hot_key("Ctrl+W").value());
    EXPECT_EQ(page.check(), "\"Open\" and \"More: Close\" have the same hot key Ctrl+W.");
    first->set_hot_key({});
    EXPECT_EQ(page.check(), "");
    page.save();
    ASSERT_EQ(saved.size(), 2U);
    EXPECT_TRUE(saved.at("a").empty());
    page.reset();
    page.save();
    EXPECT_EQ(to_string(saved.at("a")), "Ctrl+O");
}

}  // namespace
}  // namespace dc::app
