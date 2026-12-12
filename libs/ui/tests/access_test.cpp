// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the accessibility tree: the nodes, the changes from frame to frame, and the actions.

#include <algorithm>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

#if defined(DC_UI_TEST_ACCESSKIT)
#include "platform/accesskit_bridge.hpp"
#endif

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
    const f32 before = f.volume->value();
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

#if defined(DC_UI_TEST_ACCESSKIT)
/// Gives the label of an AccessKit node, or an empty string.
std::string label_of(const accesskit_node* node) {
    char* text = accesskit_node_label(node);
    std::string label = text != nullptr ? text : "";
    accesskit_string_free(text);
    return label;
}

/// A slider node keeps its name, its number and its actions in AccessKit; a disabled toggle has no click.
TEST(AccessKitBridge, ConvertsNodes) {
    AccessNode slider;
    slider.id = 7;
    slider.role = Role::slider;
    slider.name = "Tempo";
    slider.value = "50%";
    slider.bounds = {10, 20, 34, 170};
    slider.number = AccessNumber{0.5, 0, 1, 0.01};
    slider.focusable = true;
    accesskit_node* n = detail::make_accesskit_node(slider);
    EXPECT_EQ(accesskit_node_role(n), ACCESSKIT_ROLE_SLIDER);
    EXPECT_EQ(label_of(n), "Tempo");
    const accesskit_opt_double value = accesskit_node_numeric_value(n);
    ASSERT_TRUE(value.has_value);
    EXPECT_DOUBLE_EQ(value.value, 0.5);
    EXPECT_TRUE(accesskit_node_supports_action(n, ACCESSKIT_ACTION_FOCUS));
    EXPECT_TRUE(accesskit_node_supports_action(n, ACCESSKIT_ACTION_SET_VALUE));
    EXPECT_TRUE(accesskit_node_supports_action(n, ACCESSKIT_ACTION_INCREMENT));
    EXPECT_FALSE(accesskit_node_supports_action(n, ACCESSKIT_ACTION_CLICK));
    const accesskit_opt_rect bounds = accesskit_node_bounds(n);
    ASSERT_TRUE(bounds.has_value);
    EXPECT_DOUBLE_EQ(bounds.value.x1, 44.0);
    EXPECT_DOUBLE_EQ(bounds.value.y1, 190.0);
    accesskit_node_free(n);

    AccessNode toggle;
    toggle.id = 8;
    toggle.role = Role::toggle;
    toggle.name = "Sync";
    toggle.toggled = true;
    toggle.clickable = true;
    toggle.disabled = true;
    n = detail::make_accesskit_node(toggle);
    EXPECT_EQ(accesskit_node_role(n), ACCESSKIT_ROLE_BUTTON);
    const accesskit_opt_toggled state = accesskit_node_toggled(n);
    ASSERT_TRUE(state.has_value);
    EXPECT_EQ(state.value, ACCESSKIT_TOGGLED_TRUE);
    EXPECT_TRUE(accesskit_node_is_disabled(n));
    EXPECT_FALSE(accesskit_node_supports_action(n, ACCESSKIT_ACTION_CLICK));
    accesskit_node_free(n);

    EXPECT_EQ(detail::accesskit_role_of(Role::none, window_access_id), ACCESSKIT_ROLE_WINDOW);
    EXPECT_EQ(detail::accesskit_role_of(Role::none, 9), ACCESSKIT_ROLE_GENERIC_CONTAINER);
    EXPECT_EQ(detail::accesskit_role_of(Role::text_area, 9), ACCESSKIT_ROLE_MULTILINE_TEXT_INPUT);
}

/// The whole tree of a root becomes one AccessKit update, and activation marks the channel active.
TEST(AccessKitBridge, TreeAndActivation) {
    Root root(test::floor_dark());
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    col.emplace<Button>("Play");
    col.emplace<Slider>(0.25f);
    root.layout({400, 300});
    const AccessUpdate tree = make_access_tree(root);
    accesskit_tree_update* update = detail::make_accesskit_update(tree, 2.0f, "Deck");
    ASSERT_NE(update, nullptr);
    accesskit_tree_update_free(update);

    auto channel = std::make_shared<detail::AccessChannel>(nullptr);
    channel->set_title("Deck");
    detail::AccessKitHandlers handlers{channel};
    EXPECT_FALSE(channel->active());
    accesskit_tree_update* first = detail::accesskit_on_activate(&handlers);
    ASSERT_NE(first, nullptr);
    accesskit_tree_update_free(first);
    EXPECT_TRUE(channel->active());
    EXPECT_TRUE(channel->take_full());
    EXPECT_FALSE(channel->take_full());
    detail::accesskit_on_deactivate(&handlers);
    EXPECT_FALSE(channel->active());
}
#endif

}  // namespace
}  // namespace dc::ui
