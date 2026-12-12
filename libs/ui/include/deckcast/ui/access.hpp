// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The accessibility tree: what screen readers and other assistive technology see of a window. Root makes the tree
/// from the widgets, AccessTracker gives the changes after each frame, and Root::perform runs the actions that
/// assistive technology asks for. A platform bridge, such as AccessKit, sends the tree to the operating system.

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/geometry.hpp>

namespace dc::ui {

class Root;
enum class Role;

/// The id of a node. Each widget has one id for its whole life. 0 is not an id.
using AccessId = u64;

/// The id of the window node, the root of each tree.
inline constexpr AccessId window_access_id = 1;

/// An action that assistive technology can ask a widget to do.
enum class AccessAction {
    focus,              ///< Give the widget the keyboard focus.
    click,              ///< Activate the widget, as a click or Space does.
    increment,          ///< Make the value one step larger.
    decrement,          ///< Make the value one step smaller.
    set_value,          ///< Set the numeric value to AccessRequest::value.
    show_context_menu,  ///< Open the context menu of the widget.
};

/// A request from assistive technology.
struct AccessRequest {
    AccessId target{0};                        ///< The node.
    AccessAction action{AccessAction::focus};  ///< What to do.
    f64 value{0};                              ///< The new value for set_value.
};

/// A numeric value, for sliders, meters and progress bars.
struct AccessNumber {
    f64 value{0};  ///< The value.
    f64 min{0};    ///< The smallest value.
    f64 max{1};    ///< The largest value.
    f64 step{0};   ///< The change of one increment, or 0 when it has none.

    /// Compares all fields.
    friend bool operator==(const AccessNumber& a, const AccessNumber& b) noexcept = default;
};

/// One node of the tree.
struct AccessNode {
    AccessId id{0};                      ///< The id of the widget, or window_access_id.
    Role role{};                         ///< The role. The window node has Role::none.
    std::string name;                    ///< The name that a screen reader says, such as the text of a button.
    std::string value;                   ///< The value as text, such as "75%" or the text of a field.
    Rect bounds;                         ///< The bounds in window coordinates, in logical pixels.
    std::vector<AccessId> children;      ///< The child nodes, in reading order.
    std::optional<bool> toggled;         ///< On or off, for check boxes and toggle buttons.
    std::optional<AccessNumber> number;  ///< The numeric value of sliders, knobs and faders.
    bool focusable{false};               ///< The node can take the keyboard focus.
    bool disabled{false};                ///< The node takes no input.
    bool clickable{false};               ///< The node has the click action.
    bool modal{false};                   ///< The node is a modal dialog.

    /// Compares all fields.
    friend bool operator==(const AccessNode& a, const AccessNode& b) noexcept = default;
};

/// A full tree or the changes to a tree.
struct AccessUpdate {
    std::vector<AccessNode> nodes;     ///< The new and the changed nodes. A full tree has all nodes.
    AccessId focus{window_access_id};  ///< The node with the focus: the focused widget, or the window.
    bool full{false};                  ///< True when nodes has the whole tree.
};

/// Makes the whole tree of a root. Widgets with no role, no name and no focus become part of their parent: their
/// children go to the parent node. Hidden widgets and their children are not in the tree.
[[nodiscard]] AccessUpdate make_access_tree(Root& root);

/// Gives the changes of a tree from one frame to the next.
class AccessTracker {
public:
    /// Makes the tree and gives the nodes that are new or changed since the last call, and the focus. The first
    /// call, and the first call after reset, give the full tree.
    [[nodiscard]] AccessUpdate update(Root& root);

    /// Forgets the last tree, so that the next update gives the full tree.
    void reset() noexcept { last_.clear(); }

private:
    std::unordered_map<AccessId, AccessNode> last_;
};

}  // namespace dc::ui
