// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the popup layer of Root and of the popup widgets: menus, submenus, the menu bar, drop-down lists,
// context menus, tooltips and dialogs.

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::click;
using test::key;
using test::pointer;

/// A root of 600 × 400 with a column of two buttons.
struct Fixture {
    /// Makes the root and the buttons.
    Fixture() {
        auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
        col.set_padding(Insets::all(20));
        col.set_gap(10);
        first = &col.emplace<Button>("First");
        second = &col.emplace<Button>("Second");
        root.layout({600, 400});
    }

    /// Gives the items of a small file menu. The actions add their name to the log.
    std::vector<MenuItem> file_items() {
        std::vector<MenuItem> items;
        items.emplace_back("Open", [this] { log.push_back("open"); }, "Ctrl+O");
        items.emplace_back("Save", [this] { log.push_back("save"); }, "Ctrl+S");
        items.push_back(MenuItem::separator());
        MenuItem off{"Export", [this] { log.push_back("export"); }};
        off.enabled = false;
        items.push_back(std::move(off));
        std::vector<MenuItem> recent;
        recent.emplace_back("Set A", [this] { log.push_back("a"); });
        recent.emplace_back("Set B", [this] { log.push_back("b"); });
        items.emplace_back("Recent", std::move(recent));
        return items;
    }

    /// Moves the pointer to a point.
    void move(Point p) { root.dispatch(pointer(PointerType::move, p, PointerButton::none)); }

    Root root{test::floor_dark()};
    Button* first{nullptr};
    Button* second{nullptr};
    std::vector<std::string> log;
};

/// Gives the center of a rectangle.
Point mid(const Rect& r) {
    return r.center();
}

/// Checks that a menu opens below its anchor, picks an item with a click, closes, and then calls the action.
TEST(Menu, ClickRunsActionAndCloses) {
    Fixture f;
    PopupOptions o;
    o.anchor = f.first->bounds();
    Menu& m = Menu::open(f.root.context(), f.file_items(), o);
    EXPECT_EQ(f.root.popup_count(), 1u);
    EXPECT_FLOAT_EQ(m.bounds().y, f.first->bounds().bottom() + 4);
    EXPECT_EQ(f.root.focused(), &m);
    click(f.root, mid(m.item_rect(1)));
    EXPECT_EQ(f.root.popup_count(), 0u);
    ASSERT_EQ(f.log.size(), 1u);
    EXPECT_EQ(f.log[0], "save");
}

/// Checks that the arrows skip separators and disabled items, and that Enter runs the highlighted item.
TEST(Menu, KeysSkipSeparatorsAndDisabledItems) {
    Fixture f;
    PopupOptions o;
    o.anchor = f.first->bounds();
    Menu& m = Menu::open(f.root.context(), f.file_items(), o);
    key(f.root, Key::down);
    EXPECT_EQ(m.highlighted(), 0);
    key(f.root, Key::down);
    key(f.root, Key::down);
    EXPECT_EQ(m.highlighted(), 4);  // Past the separator and the disabled Export.
    key(f.root, Key::down);
    EXPECT_EQ(m.highlighted(), 0);  // Wraps.
    key(f.root, Key::enter);
    EXPECT_EQ(f.log, std::vector<std::string>{"open"});
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that a disabled item does nothing on a click.
TEST(Menu, DisabledItemDoesNothing) {
    Fixture f;
    PopupOptions o;
    o.anchor = f.first->bounds();
    Menu& m = Menu::open(f.root.context(), f.file_items(), o);
    click(f.root, mid(m.item_rect(3)));
    EXPECT_TRUE(f.log.empty());
    EXPECT_EQ(f.root.popup_count(), 1u);
}

/// Checks that the pointer opens a submenu on the right, that Left closes it, and that an item in it closes the
/// whole chain.
TEST(Menu, Submenus) {
    Fixture f;
    PopupOptions o;
    o.anchor = f.first->bounds();
    Menu& m = Menu::open(f.root.context(), f.file_items(), o);
    f.move(mid(m.item_rect(4)));
    ASSERT_NE(m.submenu(), nullptr);
    Menu& sub = *m.submenu();
    EXPECT_EQ(f.root.popup_count(), 2u);
    EXPECT_GE(sub.bounds().x, m.bounds().right());
    // Hover opens without focus: the keys stay in the parent menu, and Right moves them into the submenu.
    EXPECT_EQ(f.root.focused(), &m);
    key(f.root, Key::right);
    EXPECT_EQ(f.root.focused(), &sub);
    EXPECT_EQ(sub.highlighted(), 0);
    key(f.root, Key::left);
    EXPECT_EQ(f.root.popup_count(), 1u);
    EXPECT_EQ(m.submenu(), nullptr);
    EXPECT_EQ(f.root.focused(), &m);
    // Open it again and click an item in it.
    f.move(mid(m.item_rect(0)));
    f.move(mid(m.item_rect(4)));
    ASSERT_NE(m.submenu(), nullptr);
    click(f.root, mid(m.submenu()->item_rect(1)));
    EXPECT_EQ(f.root.popup_count(), 0u);
    EXPECT_EQ(f.log, std::vector<std::string>{"b"});
}

/// Checks that a press outside closes the menu, that the content does not get the press, and that the focus goes
/// back.
TEST(Menu, PressOutsideCloses) {
    Fixture f;
    int clicks = 0;
    f.second->on_click([&clicks] { ++clicks; });
    f.root.set_focus(f.first, true);
    PopupOptions o;
    o.anchor = f.first->bounds();
    bool closed = false;
    o.on_close = [&closed] { closed = true; };
    Menu::open_at(f.root.context(), {300, 300}, f.file_items());
    f.root.close_popups();
    EXPECT_EQ(f.root.focused(), f.first);
    Menu::open(f.root.context(), f.file_items(), o);
    click(f.root, mid(f.second->bounds()));
    EXPECT_TRUE(closed);
    EXPECT_EQ(f.root.popup_count(), 0u);
    EXPECT_EQ(clicks, 0);
    click(f.root, mid(f.second->bounds()));
    EXPECT_EQ(clicks, 1);
}

/// Checks that Esc closes the top popup only.
TEST(Menu, EscapeClosesTopPopup) {
    Fixture f;
    PopupOptions o;
    o.anchor = f.first->bounds();
    Menu& m = Menu::open(f.root.context(), f.file_items(), o);
    m.set_highlighted(4);
    key(f.root, Key::right);
    EXPECT_EQ(f.root.popup_count(), 2u);
    key(f.root, Key::escape);
    EXPECT_EQ(f.root.popup_count(), 1u);
    key(f.root, Key::escape);
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that a menu near the bottom edge opens above its anchor, and that a menu stays in the window.
TEST(Menu, FlipsAndStaysInWindow) {
    Fixture f;
    PopupOptions o;
    o.anchor = Rect{560, 380, 30, 16};
    Menu& m = Menu::open(f.root.context(), f.file_items(), o);
    EXPECT_LE(m.bounds().bottom(), 380 - 4 + 0.01f);
    EXPECT_LE(m.bounds().right(), 600);
    EXPECT_GE(m.bounds().x, 0);
}

/// Checks that a right press opens the context menu of the widget, and that the release does not pick an item.
TEST(ContextMenu, RightPressOpensMenu) {
    Fixture f;
    Point at{};
    f.second->set_context_menu([&f, &at](Context& ctx, Point p) {
        at = p;
        Menu::open_at(ctx, p, f.file_items());
    });
    const Point p = mid(f.second->bounds());
    f.root.dispatch(pointer(PointerType::down, p, PointerButton::right));
    ASSERT_EQ(f.root.popup_count(), 1u);
    EXPECT_EQ(at, p);
    EXPECT_FLOAT_EQ(f.root.popup(0).bounds().x, std::round(p.x));
    f.root.dispatch(pointer(PointerType::up, p, PointerButton::right));
    EXPECT_EQ(f.root.popup_count(), 1u);
    EXPECT_TRUE(f.log.empty());
    // The Menu key opens it for the focused widget.
    f.root.close_popups();
    f.root.set_focus(f.second, true);
    key(f.root, Key::menu);
    EXPECT_EQ(f.root.popup_count(), 1u);
}

/// Checks the menu bar: a press opens a menu, the pointer moves to another menu, and the arrows go between menus.
TEST(MenuBar, OpensAndSwitches) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    std::vector<MenuTitle> menus;
    menus.emplace_back("File", std::vector<MenuItem>{MenuItem{"Open"}, MenuItem{"Quit"}});
    menus.emplace_back("Edit", std::vector<MenuItem>{MenuItem{"Copy"}});
    menus.emplace_back("View", std::vector<MenuItem>{MenuItem{"Zoom"}});
    auto& bar = col.emplace<MenuBar>(std::move(menus));
    root.layout({600, 400});
    click(root, mid(bar.title_rect(0)));
    EXPECT_EQ(bar.open_index(), 0);
    ASSERT_NE(bar.menu(), nullptr);
    EXPECT_FLOAT_EQ(bar.menu()->bounds().x, bar.title_rect(0).x);
    root.dispatch(pointer(PointerType::move, mid(bar.title_rect(1)), PointerButton::none));
    EXPECT_EQ(bar.open_index(), 1);
    EXPECT_EQ(root.popup_count(), 1u);
    key(root, Key::right);
    EXPECT_EQ(bar.open_index(), 2);
    EXPECT_EQ(bar.menu()->highlighted(), 0);
    key(root, Key::right);
    EXPECT_EQ(bar.open_index(), 0);
    key(root, Key::escape);
    EXPECT_EQ(bar.open_index(), -1);
    EXPECT_EQ(root.popup_count(), 0u);
}

/// Checks that the app can disable and check menu items, also from the function that runs before a menu opens.
TEST(MenuBar, UpdatesItemsBeforeOpen) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    std::vector<MenuTitle> menus;
    menus.emplace_back("File", std::vector<MenuItem>{MenuItem{"Save"}, MenuItem{"Quit"}});
    menus.emplace_back("Edit", std::vector<MenuItem>{MenuItem{"Undo"}, MenuItem{"Show tags"}});
    auto& bar = col.emplace<MenuBar>(std::move(menus));
    root.layout({600, 400});
    EXPECT_FALSE(bar.set_item_enabled(2, 0, false));
    EXPECT_FALSE(bar.set_item_checked(0, 5, true));
    EXPECT_TRUE(bar.set_item_enabled(0, 0, false));
    bool can_undo = false;
    std::vector<usize> opened;
    /// Updates the Edit menu from the state of the app.
    bar.on_before_open([&](usize menu) {
        opened.push_back(menu);
        bar.set_item_enabled(1, 0, can_undo);
        bar.set_item_checked(1, 1, true);
    });
    bar.open_menu(root.context(), 0, true);
    ASSERT_NE(bar.menu(), nullptr);
    EXPECT_FALSE(bar.menu()->items()[0].enabled);
    EXPECT_EQ(bar.menu()->highlighted(), 1);  // Keyboard opening skips the disabled Save.
    bar.open_menu(root.context(), 1);
    EXPECT_FALSE(bar.menu()->items()[0].enabled);
    EXPECT_TRUE(bar.menu()->items()[1].checked);
    can_undo = true;
    bar.open_menu(root.context(), 1);
    EXPECT_TRUE(bar.menu()->items()[0].enabled);
    EXPECT_EQ(opened, (std::vector<usize>{0, 1, 1}));
}

/// Checks the drop-down: a click opens the list with the selected option lit, and a click in it selects.
TEST(Dropdown, PicksAnOption) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    col.set_padding(Insets::all(20));
    auto& dd = col.emplace<Dropdown>(std::vector<std::string>{"Linear", "Smooth", "Sharp cut"}, 1);
    usize changed = 99;
    dd.on_change([&changed](usize i) { changed = i; });
    root.layout({600, 400});
    click(root, mid(dd.bounds()));
    ASSERT_TRUE(dd.is_open());
    auto& list = dynamic_cast<Menu&>(root.popup(0));
    EXPECT_EQ(list.highlighted(), 1);
    EXPECT_GE(list.bounds().width, dd.bounds().width);
    click(root, mid(list.item_rect(2)));
    EXPECT_FALSE(dd.is_open());
    EXPECT_EQ(dd.selected(), 2u);
    EXPECT_EQ(changed, 2u);
    EXPECT_EQ(dd.accessible_value(), "Sharp cut");
    // The arrows change the option without the list.
    key(root, Key::up);
    EXPECT_EQ(dd.selected(), 1u);
    EXPECT_EQ(root.popup_count(), 0u);
}

/// Checks that a tooltip shows after the delay, below the widget, and goes away when the pointer leaves or presses.
TEST(Tooltip, ShowsAfterDelay) {
    Fixture f;
    f.first->set_tooltip("Load the track");
    f.root.tick(10.0);
    f.move(mid(f.first->bounds()));
    f.root.tick(10.1);
    EXPECT_EQ(f.root.popup_count(), 0u);
    EXPECT_NEAR(f.root.context().requested_tick(), 10.1 + Root::tooltip_delay, 1e-9);
    f.root.tick(10.1 + Root::tooltip_delay);
    ASSERT_EQ(f.root.popup_count(), 1u);
    const auto& tip = dynamic_cast<const Tooltip&>(f.root.popup(0));
    EXPECT_EQ(tip.text(), "Load the track");
    EXPECT_GE(tip.bounds().y, f.first->bounds().bottom());
    // The tooltip takes no input: the button under it still gets the pointer.
    EXPECT_EQ(f.root.focused(), nullptr);
    f.move(mid(f.second->bounds()));
    EXPECT_EQ(f.root.popup_count(), 0u);
    // A press hides it until the pointer moves to another widget.
    f.move(mid(f.first->bounds()));
    click(f.root, mid(f.first->bounds()));
    f.root.tick(20);
    f.root.tick(30);
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that a dialog is modal: it is centered, it takes the focus and Tab stays in it, the page gets no input,
/// Enter clicks the accept button, and Esc clicks the cancel button.
TEST(Dialog, ModalKeysAndButtons) {
    Fixture f;
    int clicks = 0;
    f.first->on_click([&clicks] { ++clicks; });
    std::vector<std::string> log;
    auto make = [&log] {
        auto d = std::make_unique<Dialog>("Delete crate?", 400.0f);
        d->set_body(std::make_unique<Label>("The tracks stay in the collection."));
        d->add_button("Cancel", [&log] { log.push_back("cancel"); }, DialogButton::cancel);
        d->add_button("Delete", [&log] { log.push_back("delete"); }, DialogButton::accept);
        return d;
    };
    Dialog& d = Dialog::show(f.root.context(), make());
    EXPECT_FLOAT_EQ(d.bounds().x, 100);
    EXPECT_TRUE(f.root.in_popup(f.root.focused()));
    for (int i = 0; i < 5; ++i) {
        key(f.root, Key::tab);
        EXPECT_TRUE(f.root.in_popup(f.root.focused()));
    }
    click(f.root, mid(f.first->bounds()));
    EXPECT_EQ(clicks, 0);
    EXPECT_EQ(f.root.popup_count(), 1u);
    key(f.root, Key::enter);
    EXPECT_EQ(log, std::vector<std::string>{"delete"});
    EXPECT_EQ(f.root.popup_count(), 0u);
    Dialog::show(f.root.context(), make());
    key(f.root, Key::escape);
    EXPECT_EQ(log, (std::vector<std::string>{"delete", "cancel"}));
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that Enter does nothing while the accept button is not enabled, and clicks it again once it is.
/// The body is a slider, which takes the focus and does not use Enter, so that Enter goes to the dialog.
TEST(Dialog, EnterSkipsADisabledAcceptButton) {
    Fixture f;
    std::vector<std::string> log;
    auto d = std::make_unique<Dialog>("Rip disc", 400.0f);
    d->set_body(std::make_unique<Slider>(0.5f));
    d->add_button("Cancel", [&log] { log.push_back("cancel"); }, DialogButton::cancel);
    Button& rip = d->add_button("Rip", [&log] { log.push_back("rip"); }, DialogButton::accept);
    rip.set_enabled(false);
    Dialog::show(f.root.context(), std::move(d));
    EXPECT_TRUE(key(f.root, Key::enter));
    EXPECT_TRUE(log.empty());
    EXPECT_EQ(f.root.popup_count(), 1u);
    rip.set_enabled(true);
    key(f.root, Key::enter);
    EXPECT_EQ(log, std::vector<std::string>{"rip"});
    EXPECT_EQ(f.root.popup_count(), 0u);
}

/// Checks that a popup can close itself from its own callback, and that a freed anchor widget closes its list.
TEST(Popup, SafeClosing) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    auto& dd = col.emplace<Dropdown>(std::vector<std::string>{"A", "B"});
    root.layout({300, 300});
    dd.open_list(root.context());
    EXPECT_EQ(root.popup_count(), 1u);
    col.clear_children();
    EXPECT_EQ(root.popup_count(), 0u);
    root.layout({300, 300});
    SoftwareSurface s({300, 300});
    root.paint(s.begin());
    s.end();
}

}  // namespace
}  // namespace dc::ui
