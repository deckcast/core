// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Functions that find and click widgets in the tests of dc_app.

#include <deckcast/ui/ui.hpp>

#include <functional>
#include <string>

namespace dc::app {

/// Finds the first widget of a type below a widget for which a function gives true. Without the function, each widget
/// of the type is right.
template <class W>
W* find_widget(const ui::Widget& from, const std::function<bool(const W&)>& accept = {}) {
    for (const auto& child : from.children()) {
        if (auto* match = dynamic_cast<W*>(child.get()); match != nullptr && (!accept || accept(*match))) {
            return match;
        }
        if (auto* deeper = find_widget<W>(*child, accept)) {
            return deeper;
        }
    }
    return nullptr;
}

/// Clicks the button with a text. Lay out the root first. Does nothing when there is no such button.
inline void click_button(ui::Root& root, const ui::Widget& from, const std::string& text) {
    const auto* button = find_widget<ui::Button>(from, [&](const ui::Button& b) { return b.text() == text; });
    if (button == nullptr) {
        return;
    }
    const ui::Rect& r = button->bounds();
    ui::PointerEvent e;
    e.position = {r.x + r.width / 2, r.y + r.height / 2};
    e.button = ui::PointerButton::left;
    for (const auto type : {ui::PointerType::down, ui::PointerType::up}) {
        e.type = type;
        (void)root.dispatch(e);
    }
}

}  // namespace dc::app
