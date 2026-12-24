// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/command.hpp>
#include <deckcast/ui/ui.hpp>

#include <gtest/gtest.h>

#include <memory>

namespace dc::app {
namespace {

/// A table with some commands, and the values that they change.
struct Fixture {
    int opened{0};
    int removed{0};
    bool has_file{false};
    bool dark{true};
    bool list_focus{false};
    ui::Root root{ui::Theme::make(ui::Product::label, ui::Mode::dark)};
    CommandTable commands{
        {.id = "file.open", .label = "Open...", .hot_key = "Ctrl+O", .action = [this] { ++opened; }},
        {.id = "edit.remove",
         .label = "Remove",
         .hot_key = "Del",
         .action = [this] { ++removed; },
         .enabled = [this] { return has_file; },
         .hot_key_if = [this] { return list_focus; }},
        {.id = "view.dark", .label = "Dark", .action = [this] { dark = !dark; }, .checked = [this] { return dark; }},
        {.id = "help.later", .label = "Later"},
    };

    /// Sends the hot key of a text to the table.
    bool press(const char* text, ui::KeyType type = ui::KeyType::down) {
        const HotKey key = parse_hot_key(text).value();
        ui::KeyEvent e;
        e.type = type;
        e.key = key.key;
        e.character = key.character;
        e.modifiers = key.modifiers;
        return commands.handle_key(root, e);
    }
};

/// Checks that a hot key does its command, and only with its own modifiers and when the key goes down.
TEST(CommandTable, HotKeyRunsTheCommand) {
    Fixture f;
    EXPECT_TRUE(f.commands.problems().empty());
    EXPECT_TRUE(f.press("Ctrl+O"));
    EXPECT_EQ(f.opened, 1);
    EXPECT_FALSE(f.press("Ctrl+Shift+O"));
    EXPECT_FALSE(f.press("O"));
    EXPECT_FALSE(f.press("Ctrl+O", ui::KeyType::up));
    EXPECT_EQ(f.opened, 1);
}

/// Checks that a disabled command does nothing, and that hot_key_if limits only the key.
TEST(CommandTable, StateLimitsTheCommand) {
    Fixture f;
    f.list_focus = true;
    EXPECT_FALSE(f.press("Delete"));
    EXPECT_FALSE(f.commands.run("edit.remove"));
    f.has_file = true;
    EXPECT_TRUE(f.press("Delete"));
    f.list_focus = false;
    EXPECT_FALSE(f.press("Delete"));
    EXPECT_TRUE(f.commands.menu_item("edit.remove").enabled);
    EXPECT_TRUE(f.commands.run("edit.remove"));
    EXPECT_EQ(f.removed, 2);
    EXPECT_FALSE(f.commands.run("help.later"));
    EXPECT_FALSE(f.commands.run("no.command"));
}

/// Checks that no command acts behind an open popup.
TEST(CommandTable, PopupKeepsTheKeys) {
    Fixture f;
    f.root.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical));
    f.root.layout({400, 300});
    ui::Dialog::show(f.root.context(), std::make_unique<ui::Dialog>("Question"));
    EXPECT_FALSE(f.press("Ctrl+O"));
    f.root.close_popups();
    EXPECT_TRUE(f.press("Ctrl+O"));
}

/// Checks that the table reports ids and hot keys that occur two times and hot keys that are not valid.
TEST(CommandTable, ReportsProblems) {
    CommandTable t{
        {.id = "a", .label = "A", .hot_key = "Ctrl+A"},
        {.id = "a", .label = "A again"},
        {.id = "b", .label = "B", .hot_key = "ctrl+a"},
        {.id = "c", .label = "C", .hot_key = "Ctrl+?"},
    };
    EXPECT_EQ(t.problems().size(), 3U);
    ASSERT_EQ(t.commands().size(), 3U);
    EXPECT_EQ(t.find("a")->label, "A");
    EXPECT_FALSE(t.hot_key("a").empty());
    EXPECT_TRUE(t.hot_key("b").empty());  // A menu does not show a hot key that does nothing.
    EXPECT_EQ(t.menu_item("b").shortcut, "");
    EXPECT_EQ(t.menu_item("c").shortcut, "");
}

/// Checks the text of tooltips and menu items.
TEST(CommandTable, Texts) {
    Fixture f;
    EXPECT_EQ(f.commands.tooltip("file.open", "Open folder"), "Open folder (Ctrl+O)");
    EXPECT_EQ(f.commands.tooltip("view.dark", "Dark"), "Dark");
    const ui::MenuItem remove = f.commands.menu_item("edit.remove");
    EXPECT_EQ(remove.text, "Remove");
    EXPECT_EQ(remove.shortcut, "Delete");
    EXPECT_FALSE(remove.enabled);
    EXPECT_FALSE(f.commands.menu_item("help.later").enabled);
    EXPECT_FALSE(f.commands.menu_item("no.command").enabled);
}

/// Checks that the menu bar has the commands, and updates their state before a menu opens.
TEST(CommandMenuBar, ShowsAndUpdatesTheCommands) {
    Fixture f;
    auto& bar = f.root.set_content(std::make_unique<CommandMenuBar>(
        f.commands, std::vector<CommandMenu>{{"File", {"file.open", "-", "edit.remove", {"More", {"view.dark"}}}},
                                             {"View", {"view.dark"}}}));
    f.root.layout({600, 40});
    ASSERT_EQ(bar.menus().size(), 2U);
    const auto& file = bar.menus()[0].items;
    ASSERT_EQ(file.size(), 4U);
    EXPECT_EQ(file[0].shortcut, "Ctrl+O");
    EXPECT_TRUE(file[1].is_separator);
    EXPECT_FALSE(file[2].enabled);
    ASSERT_EQ(file[3].submenu.size(), 1U);
    EXPECT_EQ(file[3].submenu[0].text, "Dark");

    f.has_file = true;
    f.dark = false;
    bar.open_menu(f.root.context(), 0);
    EXPECT_TRUE(bar.menus()[0].items[2].enabled);
    EXPECT_TRUE(bar.menus()[1].items[0].checked);  // The View menu did not open yet.
    bar.update(1);
    EXPECT_FALSE(bar.menus()[1].items[0].checked);
    EXPECT_FALSE(bar.menus()[0].items[3].submenu[0].checked);  // A submenu gets the state too.
    bar.update(9);                                             // No such menu: no change.

    file[0].action();
    EXPECT_EQ(f.opened, 1);
}

/// Checks that chosen hot keys win over the defaults, and that an empty choice gives the defaults back.
TEST(CommandTable, UsesTheHotKeysOfTheUser) {
    Fixture f;
    const HotKey ctrl_o = parse_hot_key("Ctrl+O").value();
    // The user gives Ctrl+O to a different command and does not choose a new key for Open.
    f.commands.set_hot_keys({{"view.dark", ctrl_o}, {"edit.remove", HotKey{}}, {"no.command", ctrl_o}});
    EXPECT_TRUE(f.press("Ctrl+O"));
    EXPECT_FALSE(f.dark);
    EXPECT_EQ(f.opened, 0);
    EXPECT_TRUE(f.commands.hot_key("file.open").empty());
    EXPECT_EQ(f.commands.default_hot_key("file.open"), ctrl_o);
    EXPECT_TRUE(f.commands.default_hot_key("no.command").empty());
    EXPECT_EQ(f.commands.menu_item("view.dark").shortcut, "Ctrl+O");
    EXPECT_EQ(f.commands.changed_hot_keys().size(), 3U);

    f.commands.set_hot_keys({});
    EXPECT_TRUE(f.press("Ctrl+O"));
    EXPECT_EQ(f.opened, 1);
    EXPECT_TRUE(f.commands.changed_hot_keys().empty());
    EXPECT_TRUE(f.commands.problems().empty());
}

}  // namespace
}  // namespace dc::app
