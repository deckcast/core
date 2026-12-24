// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the view editor in a window with movable panels.

#include <deckcast/app/view_editor.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "widget_finder.hpp"

namespace dc::app {
namespace {

/// The panels of the test window.
const std::vector<PanelName> kPanels{{"a", "Deck A"}, {"b", "Deck B"}, {"queue", "Queue"}};

/// A window with two views of the program, tabs and the View menu.
class ViewWindow final : public MainWindow {
public:
    /// Builds the window.
    explicit ViewWindow(ui::Root& root) : MainWindow(root, {}) {
        add_app_commands("Quit", "Test");
        add_panel_commands(kPanels);
        add_menus({{"File", {"app.settings", "app.mode", "app.exit"}},
                   {"View", view_menu()},
                   {"Window", panel_menu(kPanels)}});
        tabs = &add_header().emplace<PageTabs>(commands(), view_commands());
        use_navigation(*tabs);
        panels = &add_body<PanelView>();
        for (const PanelName& p : kPanels) {
            panels->add_panel(p.id, p.title);
        }
        panels->add_view("Decks", {"decks", {{"a", {0, 0, 60, 120}}, {"b", {60, 0, 60, 120}}}});
        panels->add_view("Queue", {"queue", {{"queue", {}}}});
        use_panels(*panels);
        set_actions({.save_hot_keys = [this](const HotKeys& k) { keys = k; },
                     .save_layout = [this](const Settings& s) { saved = s; }});
        show_page(0);
    }

    /// Gives the texts of the tabs on the screen. The tab that is on has a star.
    [[nodiscard]] std::vector<std::string> tab_texts() const {
        std::vector<std::string> out;
        for (const auto& child : tabs->children()) {
            if (const auto* tab = dynamic_cast<const ui::ToggleButton*>(child.get());
                tab != nullptr && tab->visible()) {
                out.push_back(tab->text() + (tab->on() ? "*" : ""));
            }
        }
        return out;
    }

    PageTabs* tabs;
    PanelView* panels;
    HotKeys keys;
    Settings saved;
};

using Texts = std::vector<std::string>;

/// A root with the window and the open editor.
class ViewEditorTest : public ::testing::Test {
protected:
    /// Opens the editor.
    ViewEditorTest() {
        layout();
        editor_ = window_.show_view_editor();
        layout();
    }

    /// Lays out the window.
    void layout() { root_.layout({1200, 900}); }
    /// Clicks a button of the editor.
    void click(const std::string& button) {
        click_button(root_, *editor_, button);
        layout();
    }
    /// Changes the name of the shown view, as the user does.
    void type_name(const std::string& text) {
        auto* field = find_widget<ui::TextField>(*editor_);
        field->set_text({});
        root_.set_focus(field);
        ui::KeyEvent e;
        e.text = text;
        root_.dispatch(e);
        layout();
    }
    /// Clicks the check box of a panel.
    void click_check(const std::string& panel) {
        auto* box =
            find_widget<ui::CheckBox>(*editor_, [&](const ui::CheckBox& b) { return b.accessible_name() == panel; });
        ASSERT_NE(box, nullptr);
        ui::PointerEvent e;
        e.position = {box->bounds().x + 8, box->bounds().center().y};
        e.button = ui::PointerButton::left;
        for (const auto type : {ui::PointerType::down, ui::PointerType::up}) {
            e.type = type;
            root_.dispatch(e);
        }
        layout();
    }
    /// Gives the hot key of a command as text.
    [[nodiscard]] std::string key(const char* id) const { return to_string(window_.commands().hot_key(id)); }

    ui::Root root_{ui::Theme::make(ui::Product::air, ui::Mode::dark)};
    ViewWindow window_{root_};
    ViewEditor* editor_{nullptr};
};

/// Checks the tabs, the commands and the menu of the views of the program.
TEST_F(ViewEditorTest, TheProgramHasItsViews) {
    ASSERT_NE(editor_, nullptr);
    EXPECT_EQ(window_.problems(), Texts{});
    EXPECT_EQ(window_.tab_texts(), (Texts{"Decks*", "Queue"}));
    EXPECT_FALSE(window_.commands().visible("view.3"));
    EXPECT_TRUE(window_.commands().run("view.next"));
    EXPECT_EQ(window_.tab_texts(), (Texts{"Decks", "Queue*"}));
    EXPECT_TRUE(window_.commands().run("view.next"));
    EXPECT_TRUE(window_.commands().run("view.previous"));
    EXPECT_TRUE(window_.commands().checked("view.2"));
    EXPECT_FALSE(window_.commands().run("view.3"));
}

/// Checks a new view from the button to the tab, and that a restart keeps it.
TEST_F(ViewEditorTest, MakesAView) {
    click("New view");
    EXPECT_EQ(editor_->selected(), 2U);
    type_name("My view");
    click_check("Deck B");
    click_check("Queue");
    EXPECT_EQ(window_.tab_texts().size(), 2U);  // Nothing changes before Save.
    click("Save");
    EXPECT_EQ(root_.popup_count(), 0U);
    EXPECT_EQ(window_.tab_texts(), (Texts{"Decks*", "Queue", "My view"}));
    EXPECT_EQ(key("view.3"), "Ctrl+3");
    window_.commands().run("view.3");
    EXPECT_TRUE(window_.panels->panel("b")->visible());
    EXPECT_TRUE(window_.panels->panel("queue")->visible());
    EXPECT_FALSE(window_.panels->panel("a")->visible());

    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ViewWindow next(root);
    next.load_layout(window_.saved);
    EXPECT_EQ(next.tab_texts(), (Texts{"Decks*", "Queue", "My view"}));
    EXPECT_EQ(next.panels->views(), window_.panels->views());
}

/// Checks that Cancel changes nothing.
TEST_F(ViewEditorTest, CancelChangesNothing) {
    const auto before = window_.panels->views();
    click("Duplicate");
    type_name("Copy");
    click("Cancel");
    EXPECT_EQ(root_.popup_count(), 0U);
    EXPECT_EQ(window_.panels->views(), before);
    EXPECT_EQ(window_.tab_texts().size(), 2U);
}

/// Checks that a deleted view stays away after a restart, that its hot key does not go to the next view, and that a
/// view that is new in the program comes at the end.
TEST_F(ViewEditorTest, DeletesAView) {
    click("Delete");
    EXPECT_EQ(editor_->selected(), 0U);
    click("Save");
    EXPECT_EQ(window_.tab_texts(), (Texts{"Queue*"}));
    EXPECT_EQ(key("view.1"), "Ctrl+2");
    EXPECT_FALSE(window_.commands().enabled("view.next"));

    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ViewWindow next(root);
    next.set_hot_keys(window_.keys);
    next.panels->add_view("Extra", {"extra", {{"a", {}}}});
    next.load_layout(window_.saved);
    EXPECT_EQ(next.tab_texts(), (Texts{"Queue*", "Extra"}));
    EXPECT_EQ(to_string(next.commands().hot_key("view.1")), "Ctrl+2");
}

/// Checks that the hot key moves with its view.
TEST_F(ViewEditorTest, MovesAView) {
    click("Move down");
    EXPECT_EQ(editor_->selected(), 1U);
    click("Save");
    EXPECT_EQ(window_.tab_texts(), (Texts{"Queue", "Decks*"}));  // The view on the screen stays.
    EXPECT_EQ(key("view.1"), "Ctrl+2");
    EXPECT_EQ(key("view.2"), "Ctrl+1");
}

/// Checks each input that the editor does not save.
TEST_F(ViewEditorTest, FindsProblems) {
    type_name(" ");
    click("Save");
    EXPECT_EQ(editor_->problem(), "Type a name for the view.");
    type_name("Queue");
    click("Save");
    EXPECT_EQ(editor_->problem(), "Two views have the name \"Queue\".");
    EXPECT_EQ(editor_->selected(), 1U);
    type_name("Library");
    const auto set_key = [this](const char* text) {
        root_.set_focus(find_widget<HotKeyField>(*editor_));
        press(root_, "Enter");
        press(root_, text);
        layout();
    };
    set_key("Ctrl+1");
    click("Save");
    EXPECT_EQ(editor_->problem(), "Two views have the hot key Ctrl+1.");
    set_key("Ctrl+Q");
    click("Save");
    EXPECT_EQ(editor_->problem(), "\"Quit\" has the hot key Ctrl+Q.");
    set_key("Ctrl+9");
    click("Save");
    EXPECT_EQ(root_.popup_count(), 0U);
    EXPECT_EQ(window_.tab_texts(), (Texts{"Queue*", "Library"}));
    EXPECT_EQ(key("view.2"), "Ctrl+9");
}

/// Checks the largest number of views and the reset of a layout.
TEST_F(ViewEditorTest, LimitsAndReset) {
    click_check("Deck A");
    click("Reset to default");
    EXPECT_TRUE(editor_->views()[0].view.layout.shows("a"));
    for (int i = 0; i < 20; ++i) {
        editor_->duplicate_view();
    }
    EXPECT_EQ(editor_->views().size(), kMaxViews);
    EXPECT_TRUE(editor_->views().back().hot_key.empty());
    for (int i = 0; i < 20; ++i) {
        editor_->delete_view();
    }
    EXPECT_EQ(editor_->views().size(), 1U);
}

/// Checks that a lock keeps the editor closed.
TEST(ViewEditor, DoesNotOpenWithALock) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ViewWindow window(root);
    window.panels->set_locked(true);
    EXPECT_EQ(window.show_view_editor(), nullptr);
    EXPECT_FALSE(window.commands().enabled("view.edit"));
}

/// Checks a layout file with damaged lists: the window always has one or more views.
TEST(ViewEditor, LoadsDamagedLists) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    ViewWindow window(root);
    Settings settings;
    settings.set("program_views", "decks queue");
    settings.set("view_list", "gone a.b");
    window.load_layout(settings);
    EXPECT_EQ(window.tab_texts(), (Texts{"Decks*", "Queue"}));
    settings.set("view_list", "queue queue user1 decks");
    window.load_layout(settings);
    EXPECT_EQ(window.tab_texts(), (Texts{"Queue", "user1", "Decks*"}));
}

}  // namespace
}  // namespace dc::app
