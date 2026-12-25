// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/command.hpp>

#include <deckcast/ui/root.hpp>

#include <utility>

namespace dc::app {

namespace {

/// Gives the id of a line between two menu items.
constexpr std::string_view kSeparator = "-";

/// Calls a state function, or gives the default when there is none.
bool state(const std::function<bool()>& function, bool fallback) {
    return function ? function() : fallback;
}

/// Makes the menu items of a list of entries.
std::vector<ui::MenuItem> make_items(const CommandTable& commands, const std::vector<CommandMenuItem>& entries) {
    std::vector<ui::MenuItem> items;
    items.reserve(entries.size());
    for (const CommandMenuItem& e : entries) {
        if (!e.submenu.empty()) {
            items.emplace_back(e.id, make_items(commands, e.submenu));
        } else if (e.id == kSeparator) {
            items.push_back(ui::MenuItem::separator());
        } else if (commands.visible(e.id)) {
            items.push_back(commands.menu_item(e.id));
        }
    }
    return items;
}

/// Makes the menu titles of a menu bar.
std::vector<ui::MenuTitle> make_titles(const CommandTable& commands, const std::vector<CommandMenu>& menus) {
    std::vector<ui::MenuTitle> titles;
    titles.reserve(menus.size());
    for (const CommandMenu& m : menus) {
        titles.emplace_back(m.title, make_items(commands, m.items));
    }
    return titles;
}

/// Adds the command ids of a list of entries and of its submenus.
void collect_ids(const std::vector<CommandMenuItem>& entries, std::vector<std::string>& ids) {
    for (const CommandMenuItem& e : entries) {
        if (!e.submenu.empty()) {
            collect_ids(e.submenu, ids);
        } else if (e.id != kSeparator) {
            ids.push_back(e.id);
        }
    }
}

}  // namespace

/// Asks the filter first.
bool CommandTable::can_run(const Command& command) const {
    return command.action && (!filter_ || filter_(command.id)) && state(command.enabled, true);
}

/// Adds each command.
CommandTable::CommandTable(std::initializer_list<Command> commands) {
    commands_.reserve(commands.size());
    for (const Command& c : commands) {
        add(c);
    }
}

/// Adds the command and its hot key to the indexes.
CommandTable& CommandTable::add(Command command) {
    const usize index = commands_.size();
    if (!by_id_.emplace(command.id, index).second) {
        problems_.push_back("The command " + command.id + " is in the table two times.");
        return *this;
    }
    if (!command.hot_key.empty()) {
        const auto parsed = parse_hot_key(command.hot_key);
        if (!parsed) {
            problems_.push_back("The hot key " + command.hot_key + " of " + command.id + " is not valid.");
            command.hot_key.clear();
        } else if (const auto [it, added] = by_hot_key_.emplace(parsed->code(), index); !added) {
            problems_.push_back("The commands " + commands_[it->second].id + " and " + command.id +
                                " have the same hot key " + command.hot_key + ".");
            command.hot_key.clear();
        } else {
            command.hot_key = to_string(*parsed);  // One form for all menus, for example "Delete" and not "Del".
        }
    }
    defaults_.push_back(parse_hot_key(command.hot_key).value_or(HotKey{}));
    commands_.push_back(std::move(command));
    return *this;
}

/// Looks in the index of the ids.
const Command* CommandTable::find(std::string_view id) const noexcept {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? nullptr : &commands_[it->second];
}

/// Keeps the hot key and the state functions.
void CommandTable::set_label(std::string_view id, std::string label) {
    if (const auto it = by_id_.find(id); it != by_id_.end()) {
        commands_[it->second].label = std::move(label);
    }
}

/// Gives out the chosen keys first, so that a chosen key wins over a default.
void CommandTable::set_hot_keys(const HotKeys& chosen) {
    by_hot_key_.clear();
    const auto assign = [this](usize index, const HotKey& key) {
        const bool free = !key.empty() && by_hot_key_.emplace(key.code(), index).second;
        commands_[index].hot_key = free ? to_string(key) : std::string();
    };
    for (usize i = 0; i < commands_.size(); ++i) {
        if (const auto it = chosen.find(commands_[i].id); it != chosen.end()) {
            assign(i, it->second);
        }
    }
    for (usize i = 0; i < commands_.size(); ++i) {
        if (!chosen.contains(commands_[i].id)) {
            assign(i, defaults_[i]);
        }
    }
}

/// Looks in the index of the ids.
HotKey CommandTable::default_hot_key(std::string_view id) const {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? HotKey{} : defaults_[it->second];
}

/// Compares each command with its default.
HotKeys CommandTable::changed_hot_keys() const {
    HotKeys out;
    for (usize i = 0; i < commands_.size(); ++i) {
        if (const HotKey now = hot_key(commands_[i].id); !(now == defaults_[i])) {
            out.emplace(commands_[i].id, now);
        }
    }
    return out;
}

/// Reads the text of the hot key.
HotKey CommandTable::hot_key(std::string_view id) const {
    const Command* c = find(id);
    return c == nullptr ? HotKey{} : parse_hot_key(c->hot_key).value_or(HotKey{});
}

/// Tells if a command can run now.
bool CommandTable::enabled(std::string_view id) const {
    const Command* c = find(id);
    return c != nullptr && can_run(*c);
}

/// Tells if a command has a check mark now.
bool CommandTable::checked(std::string_view id) const {
    const Command* c = find(id);
    return c != nullptr && state(c->checked, false);
}

/// Hides only a command that says so.
bool CommandTable::visible(std::string_view id) const {
    const Command* c = find(id);
    return c == nullptr || state(c->visible, true);
}

/// Does a command that can run now.
bool CommandTable::run(std::string_view id) const {
    const Command* c = find(id);
    if (c == nullptr || !can_run(*c)) {
        return false;
    }
    // The action can close the window and its table, so it runs from a copy.
    const auto action = c->action;
    action();
    return true;
}

/// Finds the command of the key and does it.
bool CommandTable::handle_key(const ui::Root& root, const ui::KeyEvent& event) const {
    if (event.type != ui::KeyType::down || root.popup_count() > 0) {
        return false;
    }
    const auto it = by_hot_key_.find(hot_key_of(event).code());
    if (it == by_hot_key_.end()) {
        return false;
    }
    const Command& c = commands_[it->second];
    return state(c.hot_key_if, true) && run(c.id);
}

/// Adds the hot key in parentheses.
std::string CommandTable::tooltip(std::string_view id, std::string_view text) const {
    std::string out(text);
    if (const Command* c = find(id); c != nullptr && !c->hot_key.empty()) {
        out.append(" (").append(c->hot_key).append(")");
    }
    return out;
}

/// Makes an item that runs the command through the table, so that the item obeys the present state.
ui::MenuItem CommandTable::menu_item(std::string_view id) const {
    const Command* c = find(id);
    if (c == nullptr) {
        ui::MenuItem missing{std::string(id)};
        missing.enabled = false;
        return missing;
    }
    ui::MenuItem item(c->label, [this, key = c->id] { (void)run(key); }, c->hot_key);
    item.enabled = can_run(*c);
    item.checked = state(c->checked, false);
    return item;
}

/// Makes the bar and connects the update.
CommandMenuBar::CommandMenuBar(const CommandTable& commands, std::vector<CommandMenu> menus)
    : ui::MenuBar(make_titles(commands, menus)), commands_(commands), layout_(std::move(menus)) {
    on_before_open([this](usize menu) { update(menu); });
}

/// Submenus and hot keys can change too, so all items are made again.
void CommandMenuBar::update(usize menu) {
    if (menu < layout_.size()) {
        (void)set_items(menu, make_items(commands_, layout_[menu].items));
    }
}

/// Goes through all menus.
std::vector<std::string> CommandMenuBar::command_ids() const {
    std::vector<std::string> ids;
    for (const CommandMenu& m : layout_) {
        collect_ids(m.items, ids);
    }
    return ids;
}

}  // namespace dc::app
