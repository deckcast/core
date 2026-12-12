// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of the AccessKit bridge that all backends share: the conversion of the dc_ui accessibility tree to
/// AccessKit tree updates, and the handlers that AccessKit calls. Only builds with DC_UI_HAS_ACCESSKIT.

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <accesskit.h>

#include <memory>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/access.hpp>

#include "access_channel.hpp"

namespace dc::ui::detail {

/// Gives the AccessKit role for a dc_ui role. The window node (Role::none with window_access_id) is a window.
[[nodiscard]] accesskit_role accesskit_role_of(Role role, AccessId id) noexcept;

/// Makes the AccessKit node of a dc_ui node. Bounds stay in logical pixels: the window node scales them.
/// The caller owns the result.
[[nodiscard]] accesskit_node* make_accesskit_node(const AccessNode& node);

/// Makes an AccessKit tree update from a full tree or from changes. scale converts logical to physical pixels on
/// the window node. A full tree also has the tree information. title is the name of the window node when the node
/// has no name. The caller owns the result.
[[nodiscard]] accesskit_tree_update* make_accesskit_update(const AccessUpdate& update, f32 scale,
                                                           const std::string& title);

/// Makes the first tree that the adapter gets: only the window node, with the focus on it. The full tree follows on
/// the next frame. The caller owns the result.
[[nodiscard]] accesskit_tree_update* make_accesskit_placeholder(const std::string& title);

/// The data that a backend gives to AccessKit for its handlers.
struct AccessKitHandlers {
    std::shared_ptr<AccessChannel> channel;  ///< The channel of the window.
};

/// The activation handler: tells the channel that a screen reader started, and gives the placeholder tree.
accesskit_tree_update* accesskit_on_activate(void* handlers);

/// The action handler: changes the AccessKit request to an AccessRequest and adds it to the channel.
void accesskit_on_action(accesskit_action_request* request, void* handlers);

/// The deactivation handler: tells the channel that no screen reader reads the window.
void accesskit_on_deactivate(void* handlers);

/// The data of the update factory: the update to give to AccessKit when it asks for it.
struct AccessKitFactoryData {
    const AccessUpdate* update{nullptr};  ///< The tree or the changes.
    f32 scale{1};                         ///< Logical to physical pixels.
    std::string title;                    ///< The window title.
};

/// The update factory for update_if_active: makes the tree update from AccessKitFactoryData.
accesskit_tree_update* accesskit_make_update(void* data);

/// The AccessKit adapter of one window: UI Automation on Windows, NSAccessibility on macOS and AT-SPI on Linux and
/// the BSDs. Use it on the UI thread only.
class AccessKitAdapter {
public:
    /// Makes the adapter. native is the HWND on Windows and the NSWindow on macOS; Unix does not use it.
    AccessKitAdapter(void* native, std::shared_ptr<AccessChannel> channel);
    /// Frees the adapter. Free it before the native window.
    ~AccessKitAdapter();
    AccessKitAdapter(const AccessKitAdapter&) = delete;
    AccessKitAdapter& operator=(const AccessKitAdapter&) = delete;

    /// Sends a full tree or changes, when a screen reader reads the window.
    void update(const AccessUpdate& update, f32 scale);
    /// Tells the adapter that the window got or lost the keyboard focus. Windows does this by itself.
    void set_focused(bool focused);
    /// Tells AT-SPI where the window is on the screen, in physical pixels. Only X11 knows this.
    void set_window_bounds(Rect outer, Rect inner);

private:
    std::shared_ptr<AccessKitHandlers> handlers_;
    void* adapter_{nullptr};
};

}  // namespace dc::ui::detail
