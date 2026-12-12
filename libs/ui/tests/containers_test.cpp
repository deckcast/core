// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the containers: the splitter, the panel with its menu button, the group box, the toolbar, the status
// bar, notices, and Widget::remove_child.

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

/// Checks that a drag on the bar moves it, that the panes follow, and that the minimum pane size holds.
TEST(Splitter, DragMovesTheBar) {
    Root root{test::floor_dark()};
    auto& split = root.set_content(std::make_unique<Splitter>(Axis::horizontal));
    auto& left = split.set_first(std::make_unique<Widget>());
    auto& right = split.set_second(std::make_unique<Widget>());
    f32 changed = -1;
    split.on_change([&changed](f32 r) { changed = r; });
    root.layout({408, 200});
    EXPECT_FLOAT_EQ(split.bar().x, 200);
    EXPECT_FLOAT_EQ(left.bounds().width, 200);
    EXPECT_FLOAT_EQ(right.bounds().x, 208);
    const Point grab = split.bar().center();
    root.dispatch(pointer(PointerType::down, grab));
    root.dispatch(pointer(PointerType::move, {grab.x + 100, grab.y}));
    root.layout({408, 200});
    EXPECT_FLOAT_EQ(split.bar().x, 300);
    EXPECT_FLOAT_EQ(changed, 0.75f);
    EXPECT_FLOAT_EQ(right.bounds().width, 100);
    // The second pane keeps its minimum size of 60.
    root.dispatch(pointer(PointerType::move, {grab.x + 300, grab.y}));
    root.dispatch(pointer(PointerType::up, {grab.x + 300, grab.y}));
    root.layout({408, 200});
    EXPECT_FLOAT_EQ(right.bounds().width, 60);
}

/// Checks that the arrows, Home and End move a focused vertical splitter.
TEST(Splitter, KeysMoveTheBar) {
    Root root{test::floor_dark()};
    auto& split = root.set_content(std::make_unique<Splitter>(Axis::vertical));
    split.set_first(std::make_unique<Widget>());
    split.set_second(std::make_unique<Widget>());
    split.set_min_pane(40);
    root.layout({200, 408});
    root.set_focus(&split, true);
    key(root, Key::down);
    root.layout({200, 408});
    EXPECT_FLOAT_EQ(split.bar().y, 210);
    key(root, Key::home);
    root.layout({200, 408});
    EXPECT_FLOAT_EQ(split.bar().y, 40);
    key(root, Key::end);
    root.layout({200, 408});
    EXPECT_FLOAT_EQ(split.bar().y, 400 - 40);
    EXPECT_EQ(split.accessible_value(), "90%");
}

/// Checks that a pane that is replaced is freed, and that Root forgets its focus.
TEST(Splitter, ReplacedPaneIsForgotten) {
    Root root{test::floor_dark()};
    auto& split = root.set_content(std::make_unique<Splitter>());
    auto& b = split.set_first(std::make_unique<Button>("Old"));
    split.set_second(std::make_unique<Widget>());
    root.layout({400, 200});
    root.set_focus(&b, true);
    split.set_first(std::make_unique<Button>("New"));
    EXPECT_EQ(root.focused(), nullptr);
    EXPECT_EQ(split.children().size(), 2u);
    root.layout({400, 200});
    SoftwareSurface s({400, 200});
    root.paint(s.begin());
    s.end();
}

/// Checks that the menu button of a panel opens its menu below it, with the right edges in line.
TEST(Panel, MenuButtonOpensMenu) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    col.set_padding(Insets::all(20));
    auto& panel = col.emplace<Panel>("Singer rotation");
    panel.set_body(std::make_unique<Label>("Dana K."));
    int added = 0;
    panel.set_menu({MenuItem{"Add singer", [&added] { ++added; }}});
    root.layout({500, 400});
    ASSERT_NE(panel.menu_button(), nullptr);
    const Rect button = panel.menu_button()->bounds();
    EXPECT_FLOAT_EQ(button.right(), panel.bounds().right() - 8);
    click(root, button.center());
    ASSERT_EQ(root.popup_count(), 1u);
    auto& menu = dynamic_cast<Menu&>(root.popup(0));
    EXPECT_FLOAT_EQ(menu.bounds().right(), button.right());
    click(root, menu.item_rect(0).center());
    EXPECT_EQ(added, 1);
    // A new menu replaces the button. A panel with no items has no button.
    panel.set_menu({});
    EXPECT_EQ(panel.menu_button(), nullptr);
    EXPECT_EQ(panel.children().size(), 1u);
}

/// Checks that a group box puts its body inside the frame, below the legend.
TEST(GroupBox, BodyIsInsideTheFrame) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    auto& g = col.emplace<GroupBox>("Master volume");
    auto& body = g.set_body(std::make_unique<Slider>(0.5f));
    root.layout({300, 300});
    EXPECT_GT(body.bounds().y, g.bounds().y + 14);
    EXPECT_FLOAT_EQ(body.bounds().x, g.bounds().x + 14);
    EXPECT_FLOAT_EQ(body.bounds().right(), g.bounds().right() - 14);
    EXPECT_FLOAT_EQ(g.bounds().bottom(), body.bounds().bottom() + 14);
    EXPECT_EQ(g.accessible_name(), "Master volume");
}

/// Checks the roles and the names of the toolbar, the status bar and the notices.
TEST(Containers, RolesAndNames) {
    Toolbar tools;
    tools.emplace<Button>("Open");
    tools.add_separator();
    EXPECT_EQ(tools.role(), Role::toolbar);
    EXPECT_EQ(tools.children().size(), 2u);
    StatusBar status("Ready", "12 files");
    EXPECT_EQ(status.role(), Role::status);
    EXPECT_EQ(status.accessible_name(), "Ready, 12 files");
    status.set_right({});
    EXPECT_EQ(status.accessible_name(), "Ready");
    const Notice ok(NoticeKind::success, "Disc ripped", "12 tracks");
    const Notice bad(NoticeKind::error, "Stream disconnected");
    EXPECT_EQ(ok.role(), Role::status);
    EXPECT_EQ(bad.role(), Role::alert);
    EXPECT_EQ(ok.accessible_name(), "Disc ripped. 12 tracks");
    EXPECT_EQ(bad.accessible_name(), "Stream disconnected");
}

/// Checks that remove_child gives the child back, and gives nullptr for a widget that is not a child.
TEST(Widget, RemoveChild) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    auto& a = col.emplace<Button>("A");
    col.emplace<Button>("B");
    root.layout({200, 200});
    root.dispatch(pointer(PointerType::move, a.bounds().center(), PointerButton::none));
    EXPECT_EQ(root.hovered(), &a);
    auto taken = col.remove_child(&a);
    ASSERT_EQ(taken.get(), &a);
    EXPECT_EQ(taken->parent(), nullptr);
    EXPECT_EQ(taken->root(), nullptr);
    EXPECT_EQ(root.hovered(), nullptr);
    EXPECT_EQ(col.children().size(), 1u);
    EXPECT_EQ(col.remove_child(&a), nullptr);
}

}  // namespace
}  // namespace dc::ui
