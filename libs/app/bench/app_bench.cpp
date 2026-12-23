// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the command table: each key press looks for a command, and each menu asks for the state of its items.

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

#include <deckcast/app/command.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {
namespace {

constexpr int kCommands = 500;

/// Makes a table with 500 commands. The letters and digits with modifiers give 252 of them a hot key.
CommandTable big_table() {
    static const std::string keys = "abcdefghijklmnopqrstuvwxyz0123456789";
    static const std::vector<std::string> modifiers{"Ctrl+",       "Alt+",       "Shift+",         "Ctrl+Alt+",
                                                    "Ctrl+Shift+", "Alt+Shift+", "Ctrl+Alt+Shift+"};
    CommandTable table;
    for (usize i = 0; i < static_cast<usize>(kCommands); ++i) {
        const usize m = i / keys.size();
        std::string hot_key = m < modifiers.size() ? modifiers[m] + keys[i % keys.size()] : std::string();
        table.add({.id = "group.command" + std::to_string(i),
                   .label = "Command " + std::to_string(i),
                   .hot_key = std::move(hot_key),
                   .action = [] {}});
    }
    return table;
}

/// Finds and does the command of a hot key.
void BM_HotKey(benchmark::State& state) {
    const CommandTable table = big_table();
    const ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ui::KeyEvent e;
    e.character = 'q';
    e.modifiers = ui::mod_control | ui::mod_shift;
    for (auto _ : state) {
        benchmark::DoNotOptimize(table.handle_key(root, e));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_HotKey);

/// Gets a key that no command uses, as each key of a text does.
void BM_HotKeyMiss(benchmark::State& state) {
    const CommandTable table = big_table();
    const ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ui::KeyEvent e;
    e.character = 'q';
    for (auto _ : state) {
        benchmark::DoNotOptimize(table.handle_key(root, e));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_HotKeyMiss);

/// Updates the state of a menu with 20 commands, as each opening of a menu does.
void BM_MenuUpdate(benchmark::State& state) {
    const CommandTable table = big_table();
    std::vector<CommandMenuItem> items;
    for (int i = 0; i < 20; ++i) {
        items.emplace_back("group.command" + std::to_string(i * 7));
    }
    CommandMenuBar bar(table, {{"Menu", std::move(items)}});
    for (auto _ : state) {
        bar.update(0);
    }
    state.SetItemsProcessed(state.iterations() * 20);
}
BENCHMARK(BM_MenuUpdate);

}  // namespace
}  // namespace dc::app
