// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the main window base class on a root with no native window.

#include <deckcast/app/main_window.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::app {
namespace {

/// A window with three pages and tabs.
class TestWindow final : public MainWindow {
public:
    /// Builds the window. extra is one more id for the File menu.
    explicit TestWindow(ui::Root& root, const std::string& extra = "-") : MainWindow(root, {}) {
        add_app_commands("Quit", "DeckCast Test");
        for (int i = 0; i < 3; ++i) {
            const std::string number = std::to_string(i + 1);
            add_command(
                {.id = "view." + number, .label = "Page " + number, .hot_key = "Ctrl+" + number, .action = [this, i] {
                     show_page(static_cast<usize>(i));
                 }});
        }
        add_menus({{"File", {extra, "app.exit"}},
                   {"View", {{"Pages", {"view.1", "view.2", "view.3"}}, mode_menu()}},
                   {"Help", {"app.about"}}});
        tabs = &add_header().emplace<PageTabs>(commands(), std::vector<std::string>{"view.1", "view.2", "view.3"});
        auto& stack = add_body<PageStack>();
        for (int i = 0; i < 3; ++i) {
            stack.add_page().emplace<ui::Label>("Content " + std::to_string(i + 1));
        }
        pages = &stack;
        use_pages(stack);
        use_navigation(*tabs);
        add_status_bar();
        show_page(0);
    }

    using MainWindow::add_command;
    using MainWindow::quit;
    using MainWindow::show_message;
    using MainWindow::start_ticks;

    PageTabs* tabs;
    PageStack* pages;
    int ticks{0};
    std::vector<usize> changes;

protected:
    /// Counts the ticks.
    void on_tick() override { ++ticks; }
    /// Records the page.
    void page_changed(usize page) override { changes.push_back(page); }
};

/// Tells if a tab is on.
bool tab_on(const TestWindow& w, usize i) {
    return dynamic_cast<const ui::ToggleButton&>(*w.tabs->children()[i]).on();
}

/// Checks that a hot key shows a page, and that only its tab is on.
TEST(MainWindow, HotKeyShowsAPage) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    TestWindow w(root);
    EXPECT_TRUE(w.problems().empty());
    ui::KeyEvent e;
    e.character = '3';
    e.modifiers = ui::mod_control;
    EXPECT_TRUE(w.commands().handle_key(root, e));
    EXPECT_EQ(w.current_page(), 2U);
    EXPECT_TRUE(w.pages->page(2).visible());
    EXPECT_FALSE(w.pages->page(0).visible());
    EXPECT_TRUE(tab_on(w, 2));
    EXPECT_FALSE(tab_on(w, 0));
    w.show_page(9);
    EXPECT_EQ(w.current_page(), 2U);
    EXPECT_EQ(w.changes, (std::vector<usize>{0, 2}));
}

/// Checks that problems() finds a wrong id in a menu and a hot key that no menu shows.
TEST(MainWindow, FindsProblems) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    TestWindow w(root, "file.wrong");
    w.add_command({.id = "hidden", .label = "Hidden", .hot_key = "Ctrl+H", .action = [] {}});
    const auto problems = w.problems();
    ASSERT_EQ(problems.size(), 2U);
    EXPECT_NE(problems[0].find("file.wrong"), std::string::npos);
    EXPECT_NE(problems[1].find("hidden"), std::string::npos);
}

/// Checks that the commands of each program call the functions that the program gave.
TEST(MainWindow, CallsTheProgram) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    TestWindow w(root);
    EXPECT_TRUE(w.commands().run("app.exit"));  // No function yet: nothing happens.
    std::string calls;
    w.set_actions({.close = [&] { calls += "c"; },
                   .quit = [&] { calls += "q"; },
                   .toggle_mode = [&] { calls += "m"; },
                   .about = {}});
    EXPECT_TRUE(w.commands().run("app.exit"));
    EXPECT_TRUE(w.commands().run("app.mode"));
    w.quit();
    EXPECT_EQ(calls, "cmq");
    EXPECT_TRUE(w.can_close());
    EXPECT_TRUE(w.commands().run("app.about"));
    EXPECT_EQ(root.popup_count(), 1U);
    w.show_message("Title", "Message");
    EXPECT_EQ(root.popup_count(), 2U);
}

/// Checks that the menu commands change only the mode, and that the check mark is on the present choice.
TEST(MainWindow, ChoosesTheMode) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    TestWindow w(root);
    EXPECT_TRUE(w.commands().run("app.mode_dark"));  // No function yet: nothing happens.
    Appearance look{.accent = ui::Product::vox, .size_percent = 125};
    w.set_actions(
        {.about = {}, .appearance = [&] { return look; }, .set_appearance = [&](const Appearance& l) { look = l; }});
    const auto checked = [&](const char* id) { return w.commands().find(id)->checked(); };
    EXPECT_TRUE(checked("app.mode_system"));
    EXPECT_TRUE(w.commands().run("app.mode_light"));
    EXPECT_EQ(look, (Appearance{.mode = ModeChoice::light, .accent = ui::Product::vox, .size_percent = 125}));
    EXPECT_TRUE(checked("app.mode_light"));
    EXPECT_FALSE(checked("app.mode_system"));
    EXPECT_TRUE(w.commands().run("app.mode_system"));
    EXPECT_EQ(look.mode, ModeChoice::system);
}

/// Checks that the window gets ticks, and that the root is safe after the window is gone.
TEST(MainWindow, TicksUntilItIsGone) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    std::optional<TestWindow> w(std::in_place, root);
    root.layout({800, 600});
    root.tick(0.0);
    EXPECT_EQ(w->ticks, 0);
    w->start_ticks(0.5);
    root.tick(1.0);
    EXPECT_EQ(w->ticks, 1);
    EXPECT_DOUBLE_EQ(root.context().requested_tick(), 1.5);
    w.reset();
    root.tick(2.0);
}

/// Checks that the window object can live longer than the root, as after the user closed the native window.
TEST(MainWindow, RootCanGoFirst) {
    auto root = std::make_unique<ui::Root>(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    const TestWindow w(*root);
    root.reset();
    EXPECT_TRUE(w.problems().empty());
}

}  // namespace
}  // namespace dc::app
