// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the accessibility tree: the nodes, the changes from frame to frame, and the actions.

#include <algorithm>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// A root with a deck panel: a label, a play button, a volume slider, a sync check box and a row with no role.
struct AccessFixture {
    /// Makes the root and the widgets and does the layout.
    AccessFixture() {
        auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
        label = &col.emplace<Label>("Deck A");
        play = &col.emplace<Button>("Play");
        play->on_click([this] { ++clicks; });
        volume = &col.emplace<Slider>(0.5f);
        volume->set_accessible_name("Volume");
        auto& row = col.emplace<Stack>(Axis::horizontal);
        sync = &row.emplace<CheckBox>("Sync");
        root.layout({400, 300});
    }

    /// Gives the node with an id, or nullptr.
    static const AccessNode* node(const AccessUpdate& u, AccessId id) {
        const auto it = std::find_if(u.nodes.begin(), u.nodes.end(), [id](const AccessNode& n) { return n.id == id; });
        return it == u.nodes.end() ? nullptr : &*it;
    }

    Root root{test::floor_dark()};
    Label* label{nullptr};
    Button* play{nullptr};
    Slider* volume{nullptr};
    CheckBox* sync{nullptr};
    int clicks{0};
};

/// Checks the nodes: roles, names, values, numbers and toggles, and that widgets with no role give their children
/// to the parent node.
TEST(Access, TreeHasTheWidgets) {
    AccessFixture f;
    const AccessUpdate u = make_access_tree(f.root);
    EXPECT_TRUE(u.full);
    ASSERT_EQ(u.nodes.front().id, window_access_id);
    // The column and the row have no role, so the window node holds all four widgets.
    const std::vector<AccessId> want = {f.label->access_id(), f.play->access_id(), f.volume->access_id(),
                                        f.sync->access_id()};
    EXPECT_EQ(u.nodes.front().children, want);
    EXPECT_EQ(u.nodes.size(), 5u);
    const AccessNode* play = AccessFixture::node(u, f.play->access_id());
    ASSERT_NE(play, nullptr);
    EXPECT_EQ(play->role, Role::button);
    EXPECT_EQ(play->name, "Play");
    EXPECT_TRUE(play->clickable);
    EXPECT_TRUE(play->focusable);
    EXPECT_EQ(play->bounds, f.play->bounds());
    const AccessNode* volume = AccessFixture::node(u, f.volume->access_id());
    ASSERT_NE(volume, nullptr);
    EXPECT_EQ(volume->name, "Volume");
    ASSERT_TRUE(volume->number.has_value());
    EXPECT_DOUBLE_EQ(volume->number->value, 0.5);
    const AccessNode* sync = AccessFixture::node(u, f.sync->access_id());
    ASSERT_NE(sync, nullptr);
    EXPECT_EQ(sync->toggled, std::optional<bool>(false));
    EXPECT_EQ(u.focus, window_access_id);
}

/// Checks that the tracker gives the full tree first, then only the nodes that changed.
TEST(Access, TrackerGivesChanges) {
    AccessFixture f;
    AccessTracker tracker;
    EXPECT_EQ(tracker.update(f.root).nodes.size(), 5u);
    AccessUpdate u = tracker.update(f.root);
    EXPECT_FALSE(u.full);
    EXPECT_TRUE(u.nodes.empty());
    f.volume->set_value(0.8f);
    u = tracker.update(f.root);
    ASSERT_EQ(u.nodes.size(), 1u);
    EXPECT_EQ(u.nodes[0].id, f.volume->access_id());
    f.root.set_focus(f.play);
    u = tracker.update(f.root);
    EXPECT_EQ(u.focus, f.play->access_id());
    f.label->set_visible(false);
    u = tracker.update(f.root);
    // The window node lost a child.
    ASSERT_EQ(u.nodes.size(), 1u);
    EXPECT_EQ(u.nodes[0].id, window_access_id);
    tracker.reset();
    EXPECT_TRUE(tracker.update(f.root).full);
}

/// Checks the actions: click, focus, increment, set value and the check box toggle.
TEST(Access, ActionsReachTheWidgets) {
    AccessFixture f;
    EXPECT_TRUE(f.root.perform({f.play->access_id(), AccessAction::click}));
    EXPECT_EQ(f.clicks, 1);
    EXPECT_EQ(f.root.focused(), f.play);
    EXPECT_TRUE(f.root.perform({f.volume->access_id(), AccessAction::focus}));
    EXPECT_EQ(f.root.focused(), f.volume);
    const float before = f.volume->value();
    EXPECT_TRUE(f.root.perform({f.volume->access_id(), AccessAction::increment}));
    EXPECT_GT(f.volume->value(), before);
    EXPECT_TRUE(f.root.perform({f.volume->access_id(), AccessAction::set_value, 0.25}));
    EXPECT_FLOAT_EQ(f.volume->value(), 0.25f);
    EXPECT_TRUE(f.root.perform({f.sync->access_id(), AccessAction::click}));
    EXPECT_TRUE(f.sync->checked());
    EXPECT_FALSE(f.root.perform({f.label->access_id(), AccessAction::focus}));
    EXPECT_FALSE(f.root.perform({999999, AccessAction::click}));
    f.play->set_enabled(false);
    EXPECT_FALSE(f.root.perform({f.play->access_id(), AccessAction::click}));
    EXPECT_EQ(f.clicks, 1);
}

/// Checks that a modal dialog is a modal node under the window, and that it blocks actions on the widgets below.
TEST(Access, ModalDialogBlocksBelow) {
    AccessFixture f;
    PopupOptions options;
    options.placement = Placement::center;
    options.modal = true;
    auto& dialog = f.root.open_popup(std::make_unique<Dialog>("Eject track?"), options);
    f.root.layout({400, 300});
    const AccessUpdate u = make_access_tree(f.root);
    const AccessNode* node = AccessFixture::node(u, dialog.access_id());
    ASSERT_NE(node, nullptr);
    EXPECT_TRUE(node->modal);
    EXPECT_EQ(u.nodes.front().children.back(), dialog.access_id());
    EXPECT_FALSE(f.root.perform({f.play->access_id(), AccessAction::click}));
    EXPECT_EQ(f.clicks, 0);
}

}  // namespace
}  // namespace dc::ui
