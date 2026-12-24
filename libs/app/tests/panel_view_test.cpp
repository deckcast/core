// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the movable panels with pointer and key events on a root with no native window.

#include <deckcast/app/main_window.hpp>
#include <deckcast/app/panel_view.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::app {
namespace {

/// The panels of the test window.
const std::vector<PanelName> kPanels{{"a", "Deck A"}, {"b", "Deck B"}, {"queue", "Queue"}};

/// A window with two views of three panels.
class PanelWindow final : public MainWindow {
public:
    /// Builds the window.
    explicit PanelWindow(ui::Root& root) : MainWindow(root, {}) {
        add_panel_commands(kPanels);
        add_menus({{"View", view_menu()}, {"Window", panel_menu(kPanels)}});
        auto& view = add_body<PanelView>();
        for (const PanelName& p : kPanels) {
            view.add_panel(p.id, p.title).set_body(std::make_unique<ui::Label>(p.title));
        }
        view.add_view("First", {"first", {{"a", {0, 0, 60, 60}}, {"b", {60, 0, 60, 60}}, {"queue", {0, 60, 120, 60}}}});
        view.add_view("Second", {"second", {{"queue", {}}}});
        use_panels(view);
        panels = &view;
        set_actions({.save_layout = [this](const Settings& s) { saved.push_back(s); }});
    }

    PanelView* panels;
    std::vector<Settings> saved;
};

/// A root with the window, laid out.
class PanelViewTest : public ::testing::Test {
protected:
    /// Lays out the window.
    PanelViewTest() { layout(); }

    /// Lays out the window again.
    void layout() { root_.layout({1212, 900}); }
    /// Sends a pointer event with the left button.
    void pointer(ui::PointerType type, ui::Point at) {
        ui::PointerEvent e;
        e.type = type;
        e.position = at;
        e.button = ui::PointerButton::left;
        root_.dispatch(e);
    }
    /// Drags from one point to another point.
    void drag(ui::Point from, ui::Point to) {
        pointer(ui::PointerType::move, from);
        pointer(ui::PointerType::down, from);
        pointer(ui::PointerType::move, to);
        pointer(ui::PointerType::up, to);
        layout();
    }
    /// Presses a key.
    void key(ui::Key k, u8 modifiers = ui::mod_none) {
        ui::KeyEvent e;
        e.type = ui::KeyType::down;
        e.key = k;
        e.modifiers = modifiers;
        root_.dispatch(e);
        layout();
    }
    /// Gives the center of the handle of a panel.
    [[nodiscard]] ui::Point grip(const char* id) const { return panels().panel(id)->grip()->bounds().center(); }
    /// Gives the panels.
    [[nodiscard]] PanelView& panels() const { return *window_.panels; }
    /// Gives the place of a panel.
    [[nodiscard]] PanelRect place(const char* id) const { return panels().layout().find(id)->rect; }

    ui::Root root_{ui::Theme::make(ui::Product::air, ui::Mode::dark)};
    PanelWindow window_{root_};
};

/// Checks that the panels fill the view, with the same space between them.
TEST_F(PanelViewTest, PutsThePanelsAtTheirPlaces) {
    EXPECT_TRUE(window_.problems().empty());
    const ui::Rect a = panels().panel("a")->bounds();
    const ui::Rect b = panels().panel("b")->bounds();
    const ui::Rect queue = panels().panel("queue")->bounds();
    EXPECT_FLOAT_EQ(a.x, 0);
    EXPECT_FLOAT_EQ(b.x - a.right(), PanelView::gap);
    EXPECT_FLOAT_EQ(b.right(), 1212);
    EXPECT_FLOAT_EQ(queue.y - a.bottom(), PanelView::gap);
    EXPECT_FLOAT_EQ(queue.bottom(), 900);
}

/// Checks that a drag of the handle moves a panel at the release and saves the layout one time.
TEST_F(PanelViewTest, DragExchangesTwoPanels) {
    const ui::Point from = grip("a");
    pointer(ui::PointerType::down, from);
    pointer(ui::PointerType::move, {900, 100});
    EXPECT_EQ(place("a").x, 0);  // Only the release changes the layout.
    pointer(ui::PointerType::up, {900, 100});
    layout();
    EXPECT_EQ(place("a").x, 60);
    EXPECT_EQ(place("b").x, 0);
    EXPECT_GT(panels().panel("a")->bounds().x, 600);
    EXPECT_EQ(window_.saved.size(), 1U);
}

/// Checks that a click on the handle and a drag that Esc stops change nothing.
TEST_F(PanelViewTest, EscapeStopsADrag) {
    drag(grip("a"), {grip("a").x + 2, grip("a").y});
    pointer(ui::PointerType::down, grip("a"));
    pointer(ui::PointerType::move, {900, 100});
    key(ui::Key::escape);
    pointer(ui::PointerType::move, {910, 100});
    pointer(ui::PointerType::up, {910, 100});
    EXPECT_EQ(place("a").x, 0);
    EXPECT_TRUE(window_.saved.empty());
}

/// Checks that a drag of the space between the panels changes their size. At a corner, it moves two edges.
TEST_F(PanelViewTest, DragOfTheSpaceChangesTheSize) {
    const ui::Rect a = panels().panel("a")->bounds();
    drag({a.right() + 6, a.y + 100}, {a.right() + 6 + 102, a.y + 100});
    EXPECT_EQ(place("a").width, 70);
    EXPECT_EQ(place("b").x, 70);
    EXPECT_EQ(window_.saved.size(), 1U);
    const ui::Rect now = panels().panel("a")->bounds();
    drag({now.right() + 6, now.bottom() + 6}, {now.right() - 96, now.bottom() - 140});
    EXPECT_EQ(place("a").width, 60);
    EXPECT_LT(place("a").height, 60);
    EXPECT_EQ(place("queue").y, place("a").height);
}

/// Checks the arrow keys on the handle: they change places, and with Shift the size.
TEST_F(PanelViewTest, ArrowKeysMoveThePanel) {
    root_.set_focus(panels().panel("a")->grip());
    key(ui::Key::right);
    EXPECT_EQ(place("a").x, 60);
    key(ui::Key::left, ui::mod_shift);
    EXPECT_EQ(place("a").width, 64);
    key(ui::Key::right);
    EXPECT_EQ(place("a").x, 56);  // There is no space on the right.
}

/// Checks that the lock stops each change, and that the panel shows the lock.
TEST_F(PanelViewTest, LockStopsTheUser) {
    EXPECT_TRUE(window_.commands().run("layout.lock"));
    EXPECT_TRUE(window_.commands().checked("layout.lock"));
    EXPECT_FALSE(window_.commands().enabled("panel.a"));
    EXPECT_FALSE(window_.commands().enabled("layout.reset"));
    const ViewLayout before = panels().layout();
    drag(grip("a"), {900, 100});
    const ui::Rect a = panels().panel("a")->bounds();
    drag({a.right() + 6, a.y + 100}, {a.right() + 106, a.y + 100});
    panels().set_panel_shown("a", false);
    EXPECT_EQ(panels().layout(), before);
    EXPECT_TRUE(window_.commands().run("layout.lock"));
    EXPECT_FALSE(panels().panel("a")->grip()->locked());
}

/// Checks the commands that show and hide a panel, and the reset.
TEST_F(PanelViewTest, CommandsShowAndHide) {
    const ViewLayout before = panels().layout();
    EXPECT_TRUE(window_.commands().checked("panel.a"));
    EXPECT_TRUE(window_.commands().run("panel.a"));
    EXPECT_FALSE(window_.commands().checked("panel.a"));
    EXPECT_FALSE(panels().panel("a")->visible());
    EXPECT_TRUE(window_.commands().run("layout.reset"));
    EXPECT_EQ(panels().layout(), before);
    window_.show_page(1);
    EXPECT_FALSE(window_.commands().checked("panel.a"));  // The second view starts without this panel.
    EXPECT_FALSE(panels().panel("a")->visible());
    EXPECT_TRUE(panels().panel("queue")->visible());
    EXPECT_FALSE(panels().show(2));
}

/// Checks that a new window has the same layouts and lock from the settings.
TEST_F(PanelViewTest, KeepsTheLayoutAfterARestart) {
    drag(grip("a"), {900, 100});
    window_.commands().run("layout.lock");
    ASSERT_EQ(window_.saved.size(), 2U);
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    PanelWindow next(root);
    next.load_layout(window_.saved.back());
    EXPECT_EQ(next.panels->layout(), panels().layout());
    EXPECT_TRUE(next.panels->locked());
    EXPECT_TRUE(next.saved.empty());
}

}  // namespace
}  // namespace dc::app
