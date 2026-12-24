// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The commands of a program in one table. The menus, the tooltips and the hot keys all read this table, so that a
/// menu cannot show a hot key that does nothing.

#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <deckcast/app/hot_key.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/popup.hpp>

namespace dc::ui {
class Root;
}  // namespace dc::ui

namespace dc::app {

/// One command of a program. Use designated initializers and set only the members that the command needs.
struct Command {
    std::string id;                      ///< The fixed name, for example "file.open". Settings and controllers use it.
    std::string label;                   ///< The text in the menus, for example "Open folder...".
    std::string hot_key{};               ///< The hot key, for example "Ctrl+O", or empty for none.
    std::function<void()> action{};      ///< Does the command.
    std::function<bool()> enabled{};     ///< Tells if the command can run now. Without it, it always can.
    std::function<bool()> checked{};     ///< Tells if the menu shows a check mark. Without it, there is none.
    std::function<bool()> visible{};     ///< Tells if the menus show the command. Without it, they always do.
    std::function<bool()> hot_key_if{};  ///< Tells if the hot key acts now, for example only while a list has the
                                         ///< focus. It does not change the menu item. Without it, the key always acts.
};

/// Hot keys by the ids of their commands. An empty hot key means that the command has none.
using HotKeys = std::unordered_map<std::string, HotKey>;

/// The table of the commands. Call it on the UI thread.
class CommandTable {
public:
    /// Makes an empty table.
    CommandTable() = default;
    /// Makes a table with commands.
    CommandTable(std::initializer_list<Command> commands);

    /// Adds a command. A command with an id that is in the table already is not added. A hot key that is not valid or
    /// that another command has is not used. problems() then has a message, and a test of the program must check it.
    CommandTable& add(Command command);

    /// Gives a message for each command or hot key that add did not accept.
    [[nodiscard]] const std::vector<std::string>& problems() const noexcept { return problems_; }

    /// Gives the commands in the order of the add calls.
    [[nodiscard]] std::span<const Command> commands() const noexcept { return commands_; }

    /// Gives a command by its id, or nullptr. The pointer is valid until the next add.
    [[nodiscard]] const Command* find(std::string_view id) const noexcept;

    /// Changes the text of a command, for example after the user renamed a view. Does nothing when there is no such
    /// command.
    void set_label(std::string_view id, std::string label);

    /// Uses the hot keys that the user chose. Each other command gets its default hot key, unless the user gave that
    /// key to a different command. When two chosen hot keys are the same, only the first command of the table gets it.
    void set_hot_keys(const HotKeys& chosen);

    /// Permits only the commands for which a function gives true, for example while the screen is locked. An empty
    /// function permits all commands.
    void set_filter(std::function<bool(const std::string& id)> filter) { filter_ = std::move(filter); }

    /// Gives the hot key that a command had in add. It is empty when there is no such command or no hot key.
    [[nodiscard]] HotKey default_hot_key(std::string_view id) const;

    /// Gives the hot keys that are different from the defaults.
    [[nodiscard]] HotKeys changed_hot_keys() const;

    /// Gives the hot key of a command. It is empty when there is no such command or no hot key.
    [[nodiscard]] HotKey hot_key(std::string_view id) const;

    /// Tells if a command exists, has an action and can run now.
    [[nodiscard]] bool enabled(std::string_view id) const;

    /// Tells if a command has a check mark now.
    [[nodiscard]] bool checked(std::string_view id) const;

    /// Tells if the menus show a command now. It is true for an id that is not in the table, so that the fault shows.
    [[nodiscard]] bool visible(std::string_view id) const;

    /// Does a command. Gives false when the command is not there or cannot run now.
    bool run(std::string_view id) const;

    /// Does the command of a hot key. Gives true when a command used the key. An open menu or dialog in the root
    /// keeps the keys, so that no command acts behind it.
    bool handle_key(const ui::Root& root, const ui::KeyEvent& event) const;

    /// Gives a text with the hot key of a command, for a tooltip, for example "Save (Ctrl+S)".
    [[nodiscard]] std::string tooltip(std::string_view id, std::string_view text) const;

    /// Gives a menu item for a command, with its present state. The table must live longer than the item. A command
    /// that is not in the table gives a disabled item with the id as its text.
    [[nodiscard]] ui::MenuItem menu_item(std::string_view id) const;

private:
    /// Tells if a command has an action, and if the filter and the command itself permit it now.
    [[nodiscard]] bool can_run(const Command& command) const;

    /// Lets find use a string_view without a copy.
    struct Hash {
        using is_transparent = void;
        /// Hashes a text.
        usize operator()(std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
    };

    std::vector<Command> commands_;
    std::vector<HotKey> defaults_;  ///< The hot key of each command in add.
    std::unordered_map<std::string, usize, Hash, std::equal_to<>> by_id_;
    std::unordered_map<u32, usize> by_hot_key_;
    std::vector<std::string> problems_;
    std::function<bool(const std::string&)> filter_;
};

/// One entry of a CommandMenu: a command id, a line, or a submenu.
struct CommandMenuItem {
    /// Makes an entry for a command. The id "-" makes a line.
    CommandMenuItem(const char* command) : id(command) {}  // NOLINT(google-explicit-constructor)
    /// Makes an entry for a command. The id "-" makes a line.
    CommandMenuItem(std::string command) : id(std::move(command)) {}  // NOLINT(google-explicit-constructor)
    /// Makes a submenu.
    CommandMenuItem(std::string title, std::vector<CommandMenuItem> items)
        : id(std::move(title)), submenu(std::move(items)) {}

    std::string id;                        ///< The command id, "-" for a line, or the title of the submenu.
    std::vector<CommandMenuItem> submenu;  ///< The entries of the submenu. Empty for a command.
};

/// A menu of a CommandMenuBar.
struct CommandMenu {
    std::string title;                   ///< The title in the bar, for example "File".
    std::vector<CommandMenuItem> items;  ///< The entries.
};

/// A menu bar that shows commands of a table. Before a menu opens, the bar updates the state and the hot keys of its
/// commands.
class CommandMenuBar : public ui::MenuBar {
public:
    /// Makes a menu bar. The table must live longer than the bar and must have all the commands.
    CommandMenuBar(const CommandTable& commands, std::vector<CommandMenu> menus);

    /// Makes the items of a menu again from the present state of the commands. The bar calls it before the menu opens.
    void update(usize menu);

    /// Gives the menus with their command ids.
    [[nodiscard]] const std::vector<CommandMenu>& layout() const noexcept { return layout_; }

    /// Gives the ids of all commands in the menus and submenus.
    [[nodiscard]] std::vector<std::string> command_ids() const;

private:
    const CommandTable& commands_;
    std::vector<CommandMenu> layout_;
};

}  // namespace dc::app
