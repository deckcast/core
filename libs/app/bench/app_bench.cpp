// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the command table: each key press looks for a command, and each menu asks for the state of its items.

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

#include <deckcast/app/application.hpp>
#include <deckcast/app/command.hpp>
#include <deckcast/app/main_window.hpp>
#include <deckcast/app/panel_view.hpp>
#include <deckcast/app/settings_window.hpp>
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

/// A window with 22 pages of 40 labels each.
class ManyPages final : public MainWindow {
public:
    /// Builds the pages.
    explicit ManyPages(ui::Root& root) : MainWindow(root, {}) {
        auto& pages = add_body<PageStack>();
        for (int i = 0; i < 22; ++i) {
            auto& page = pages.add_page();
            for (int k = 0; k < 40; ++k) {
                page.emplace<ui::Label>("Label " + std::to_string(k));
            }
        }
        use_pages(pages);
    }
};

/// Changes the page and lays out the window, as a click on a tab does.
void BM_PageChange(benchmark::State& state) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ManyPages window(root);
    usize page = 0;
    for (auto _ : state) {
        page = (page + 1) % 22;
        window.show_page(page);
        root.layout({1440, 900});
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PageChange);

/// Opens the settings window with 200 hot keys and lays it out, as a click on Settings does.
void BM_OpenSettings(benchmark::State& state) {
    const CommandTable table = big_table();
    std::vector<CommandMenuItem> items;
    for (int i = 0; i < 200; ++i) {
        items.emplace_back("group.command" + std::to_string(i));
    }
    const std::vector<CommandMenu> menus{{"Menu", std::move(items)}};
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    root.set_content(std::make_unique<ui::Stack>());
    root.layout({1440, 900});
    for (auto _ : state) {
        SettingsPages pages;
        pages.push_back(std::make_unique<HotKeysPage>(table, menus, [](const HotKeys&) {}));
        SettingsDialog::show(root, std::move(pages));
        root.close_popups();
        (void)root.tick(0.0);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_OpenSettings)->Unit(benchmark::kMicrosecond);

constexpr int kPanels = 22;

/// Gives the pixel center of a widget.
ui::Point center_of(const ui::Widget& widget) {
    return widget.bounds().center();
}

/// Makes a view with 22 panels of 20 labels each: 6 columns, and 4 rows with no panel in the last two places. The
/// second layout has the panels in the opposite order.
PanelView& add_many_panels(ui::Root& root) {
    auto content = std::make_unique<PanelView>();
    PanelView& view = *content;
    std::vector<PanelPlace> places;
    std::vector<PanelPlace> opposite;
    for (int i = 0; i < kPanels; ++i) {
        const std::string id = "p" + std::to_string(i);
        auto body = std::make_unique<ui::Stack>();
        for (int k = 0; k < 20; ++k) {
            body->emplace<ui::Label>("Label " + std::to_string(k));
        }
        view.add_panel(id, "Panel " + std::to_string(i)).set_body(std::move(body));
        const int other = kPanels - 1 - i;
        places.push_back({id, {(i % 6) * 20, (i / 6) * 30, 20, 30}});
        opposite.push_back({id, {(other % 6) * 20, (other / 6) * 30, 20, 30}});
    }
    view.add_view("First", {"first", places});
    view.add_view("Second", {"second", opposite});
    root.set_content(std::move(content));
    root.layout({1920, 1080});
    return view;
}

/// Sends a pointer event with the left button.
void send_pointer(ui::Root& root, ui::PointerType type, ui::Point at) {
    ui::PointerEvent e;
    e.type = type;
    e.position = at;
    e.button = ui::PointerButton::left;
    root.dispatch(e);
}

/// Changes the view of 22 panels and lays out the window, as a hot key for a view does.
void BM_ViewChange(benchmark::State& state) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    PanelView& view = add_many_panels(root);
    for (auto _ : state) {
        view.show(1 - view.current());
        root.layout({1920, 1080});
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_ViewChange)->Unit(benchmark::kMicrosecond);

/// Handles one move of a panel drag, with no picture.
void BM_PanelDragMove(benchmark::State& state) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    const PanelView& view = add_many_panels(root);
    send_pointer(root, ui::PointerType::down, center_of(*view.panel("p0")->grip()));
    int step = 0;
    for (auto _ : state) {
        step = (step + 7) % 1000;
        send_pointer(root, ui::PointerType::move, {static_cast<f32>(200 + step), static_cast<f32>(100 + step / 2)});
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PanelDragMove)->Unit(benchmark::kMicrosecond);

/// Does one frame of an edge drag at 1920 x 1080: the move, the layout and the picture. It must take less than 16.6 ms,
/// which is one frame at 60 Hz.
void BM_PanelResizeFrame(benchmark::State& state) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    const PanelView& view = add_many_panels(root);
    const ui::Rect r = view.panel("p0")->bounds();
    const ui::Point start{r.right() + PanelView::gap / 2, r.center().y};
    send_pointer(root, ui::PointerType::move, start);
    send_pointer(root, ui::PointerType::down, start);
    bool wide = false;
    for (auto _ : state) {
        wide = !wide;
        send_pointer(root, ui::PointerType::move, {start.x + (wide ? 60.0F : 0.0F), start.y});
        benchmark::DoNotOptimize(draw_root(root, {1920, 1080}, 1.0F));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PanelResizeFrame)->Unit(benchmark::kMillisecond);

}  // namespace
}  // namespace dc::app
