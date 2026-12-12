// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/access.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

namespace {

/// Tells if a widget has a node of its own: it has a role, a name or the focus.
bool has_node(const Widget& w) {
    return w.role() != Role::none || w.focusable() || !w.accessible_name().empty();
}

/// Adds the visible widgets of a tree under a node. A widget without a node of its own gives its children to the
/// parent node.
void add(const Widget& w, std::vector<AccessNode>& nodes, usize parent) {
    if (!w.visible()) {
        return;
    }
    usize index = parent;
    if (has_node(w)) {
        AccessNode n;
        w.describe(n);
        nodes[parent].children.push_back(n.id);
        nodes.push_back(std::move(n));
        index = nodes.size() - 1;
    }
    for (const auto& c : w.children()) {
        add(*c, nodes, index);
    }
}

}  // namespace

/// Makes the window node, then the content and the popups under it in paint order.
AccessUpdate make_access_tree(Root& root) {
    AccessUpdate u;
    u.full = true;
    AccessNode window;
    window.id = window_access_id;
    window.role = Role::none;
    window.bounds = Rect{0, 0, root.size().width, root.size().height};
    u.nodes.push_back(std::move(window));
    if (Widget* content = root.content()) {
        add(*content, u.nodes, 0);
    }
    for (usize i = 0; i < root.popup_count(); ++i) {
        const usize before = u.nodes.size();
        add(root.popup(i), u.nodes, 0);
        if (root.popup_modal(i) && u.nodes.size() > before) {
            u.nodes[before].modal = true;
        }
    }
    if (const Widget* f = root.focused(); f != nullptr && f->visible()) {
        u.focus = f->access_id();
    }
    return u;
}

/// Compares the new tree with the last one and keeps the nodes that are new or changed.
AccessUpdate AccessTracker::update(Root& root) {
    AccessUpdate full = make_access_tree(root);
    AccessUpdate changes;
    changes.focus = full.focus;
    changes.full = last_.empty();
    std::unordered_map<AccessId, AccessNode> next;
    next.reserve(full.nodes.size());
    for (AccessNode& n : full.nodes) {
        const auto it = last_.find(n.id);
        if (changes.full || it == last_.end() || !(it->second == n)) {
            changes.nodes.push_back(n);
        }
        next.emplace(n.id, std::move(n));
    }
    last_ = std::move(next);
    return changes;
}

}  // namespace dc::ui
