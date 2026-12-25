// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the frame. To make new golden images after an intended change, run the tests with
// DC_UI_UPDATE_GOLDEN=1 and check the new PNG files in tests/golden before you commit them.

#include <deckcast/app/application.hpp>
#include <deckcast/app/panel_view.hpp>
#include <deckcast/app/screen_lock.hpp>
#include <deckcast/app/settings_window.hpp>
#include <deckcast/app/view_editor.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "golden_compare.hpp"
#include "widget_finder.hpp"

namespace dc::app {
namespace {

/// A window with some commands and one page.
class SampleWindow final : public MainWindow {
public:
    /// Builds the window with the functions of a program.
    explicit SampleWindow(ui::Root& root) : MainWindow(root, {}) {
        add_app_commands("Quit", "DeckCast Air");
        add_command({.id = "view.1", .label = "Auto DJ", .hot_key = "Ctrl+1", .action = [] {}});
        add_command({.id = "view.2", .label = "Live talk", .hot_key = "Ctrl+2", .action = [] {}});
        add_menus({{"File", {"app.settings", "-", "app.exit"}},
                   {"View", {{"Pages", {"view.1", "view.2"}}, "-", mode_menu()}},
                   {"Help", {"app.about"}}});
        auto& tabs = add_header().emplace<PageTabs>(commands(), std::vector<std::string>{"view.1", "view.2"});
        use_navigation(tabs);
        auto& pages = add_body<PageStack>();
        pages.add_page().emplace<ui::Label>("The first page");
        use_pages(pages);
        add_status_bar();
        show_page(0);
        set_actions({.product = ui::Product::air,
                     .appearance = [] { return Appearance{.accent = ui::Product::air}; },
                     .set_appearance = [](const Appearance&) {},
                     .save_hot_keys = [](const HotKeys&) {}});
    }
};

/// Draws the settings window at a page over the sample window.
ui::Image draw_settings(ui::Mode mode, const char* page) {
    ui::Root root(ui::Theme::make(ui::Product::air, mode));
    SampleWindow window(root);
    root.layout({900, 620});
    EXPECT_NE(window.show_settings(page), nullptr);
    return draw_root(root, {900, 620}, 1.0F);
}

/// Checks the page for the look, in dark mode.
TEST(FrameGolden, AppearancePage) {
    ui::expect_golden(draw_settings(ui::Mode::dark, "Appearance"), DC_APP_GOLDEN_DIR, "settings_appearance_dark.png");
}

/// Checks the page for the hot keys, in light mode.
TEST(FrameGolden, HotKeysPage) {
    ui::expect_golden(draw_settings(ui::Mode::light, "Hot keys"), DC_APP_GOLDEN_DIR, "settings_hot_keys_light.png");
}

/// Fills a view with four panels of a deck window.
PanelView& add_sample_panels(ui::Root& root) {
    auto content = std::make_unique<PanelView>();
    PanelView& view = *content;
    for (const auto& [id, title] : std::vector<std::pair<std::string, std::string>>{
             {"a", "Deck A"}, {"b", "Deck B"}, {"queue", "Queue"}, {"library", "Library"}}) {
        view.add_panel(id, title).set_body(std::make_unique<ui::Label>("The content of " + title));
    }
    view.add_view(
        "Decks",
        {"decks",
         {{"a", {0, 0, 60, 50}}, {"b", {60, 0, 60, 50}}, {"queue", {0, 50, 40, 70}}, {"library", {40, 50, 80, 70}}}});
    root.set_content(std::move(content));
    root.layout({900, 520});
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

/// Checks the panels while the user moves one of them, in dark mode.
TEST(FrameGolden, PanelDrag) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    const PanelView& view = add_sample_panels(root);
    send_pointer(root, ui::PointerType::down, view.panel("queue")->grip()->bounds().center());
    send_pointer(root, ui::PointerType::move, {600, 100});
    ui::expect_golden(draw_root(root, {900, 520}, 1.0F), DC_APP_GOLDEN_DIR, "panels_drag_dark.png");
}

/// Checks the edge below the pointer, in light mode.
TEST(FrameGolden, PanelEdge) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::light));
    const PanelView& view = add_sample_panels(root);
    send_pointer(root, ui::PointerType::move, {view.panel("queue")->bounds().right() + 6, 400});
    ui::expect_golden(draw_root(root, {900, 520}, 1.0F), DC_APP_GOLDEN_DIR, "panels_edge_light.png");
}

/// Draws the view editor with three views and 12 panels.
ui::Image draw_view_editor(ui::Mode mode) {
    ViewEditorData data;
    std::vector<PanelPlace> places;
    int index = 0;
    for (const char* title : {"Deck A", "Deck B", "Mixer", "Queue", "Library", "Requests", "Talk mixer",
                              "Remote guests", "Call queue", "Recorded calls", "Event log", "Rundown"}) {
        const std::string id = "p" + std::to_string(index);
        data.panels.push_back({id, title});
        places.push_back({id, {(index % 3) * 40, (index / 3) * 60, 40, 60}, index < 6});
        ++index;
    }
    const NamedView original{"Decks", {"decks", places}};
    data.views = {{original, parse_hot_key("Ctrl+1").value()},
                  {{"Live talk", ViewLayout("talk", places)}, parse_hot_key("Ctrl+3").value()},
                  {{"Weekend breakfast", ViewLayout("user1", places)}, {}}};
    data.views[0].view.layout.move_edge("p0", LayoutAxis::x, true, 20);
    data.views[0].view.layout.hide("p4");
    data.original = [&original](std::string_view id) { return id == "decks" ? &original : nullptr; };
    ui::Root root(ui::Theme::make(ui::Product::air, mode));
    root.set_content(std::make_unique<ui::Stack>());
    root.layout({900, 660});
    (void)ViewEditor::show(root, std::move(data));
    return draw_root(root, {900, 660}, 1.0F);
}

/// Checks the view editor in both modes.
TEST(FrameGolden, ViewEditor) {
    ui::expect_golden(draw_view_editor(ui::Mode::dark), DC_APP_GOLDEN_DIR, "view_editor_dark.png");
    ui::expect_golden(draw_view_editor(ui::Mode::light), DC_APP_GOLDEN_DIR, "view_editor_light.png");
}

/// Checks the dialog for the PIN, in dark mode.
TEST(FrameGolden, PinDialog) {
    ui::Root root(ui::Theme::make(ui::Product::vox, ui::Mode::dark));
    root.set_content(std::make_unique<ui::Stack>());
    root.layout({500, 420});
    (void)show_pin_dialog(root, [](const std::string&) { return std::string("The PIN is wrong."); });
    const ui::Widget& dialog = root.popup(0);
    root.layout({500, 420});
    click_button(root, dialog, "4");
    click_button(root, dialog, "Unlock");
    root.layout({500, 420});  // The text of the problem moved the buttons.
    click_button(root, dialog, "7");
    ui::expect_golden(draw_root(root, {500, 420}, 1.0F), DC_APP_GOLDEN_DIR, "pin_dialog_dark.png");
}

/// Checks the panels with the lock, in light mode.
TEST(FrameGolden, PanelLock) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::light));
    add_sample_panels(root).set_locked(true);
    root.layout({900, 520});
    ui::expect_golden(draw_root(root, {900, 520}, 1.0F), DC_APP_GOLDEN_DIR, "panels_lock_light.png");
}

}  // namespace
}  // namespace dc::app
