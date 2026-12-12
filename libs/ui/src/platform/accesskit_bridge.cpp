// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "accesskit_bridge.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui::detail {

/// Gives the AccessKit role for a dc_ui role.
accesskit_role accesskit_role_of(Role role, AccessId id) noexcept {
    switch (role) {
        case Role::none: return id == window_access_id ? ACCESSKIT_ROLE_WINDOW : ACCESSKIT_ROLE_GENERIC_CONTAINER;
        case Role::label: return ACCESSKIT_ROLE_LABEL;
        case Role::button: return ACCESSKIT_ROLE_BUTTON;
        case Role::toggle: return ACCESSKIT_ROLE_BUTTON;  // A button with a toggled state is a toggle button.
        case Role::check_box: return ACCESSKIT_ROLE_CHECK_BOX;
        case Role::radio: return ACCESSKIT_ROLE_RADIO_BUTTON;
        case Role::radio_group: return ACCESSKIT_ROLE_RADIO_GROUP;
        case Role::slider: return ACCESSKIT_ROLE_SLIDER;
        case Role::meter: return ACCESSKIT_ROLE_METER;
        case Role::progress: return ACCESSKIT_ROLE_PROGRESS_INDICATOR;
        case Role::tab_list: return ACCESSKIT_ROLE_TAB_LIST;
        case Role::group: return ACCESSKIT_ROLE_GROUP;
        case Role::text_field: return ACCESSKIT_ROLE_TEXT_INPUT;
        case Role::text_area: return ACCESSKIT_ROLE_MULTILINE_TEXT_INPUT;
        case Role::scroll_view: return ACCESSKIT_ROLE_SCROLL_VIEW;
        case Role::list: return ACCESSKIT_ROLE_LIST;
        case Role::table: return ACCESSKIT_ROLE_TABLE;
        case Role::tree: return ACCESSKIT_ROLE_TREE;
        case Role::menu: return ACCESSKIT_ROLE_MENU;
        case Role::menu_bar: return ACCESSKIT_ROLE_MENU_BAR;
        case Role::combo_box: return ACCESSKIT_ROLE_COMBO_BOX;
        case Role::dialog: return ACCESSKIT_ROLE_DIALOG;
        case Role::tooltip: return ACCESSKIT_ROLE_TOOLTIP;
        case Role::toolbar: return ACCESSKIT_ROLE_TOOLBAR;
        case Role::status: return ACCESSKIT_ROLE_STATUS;
        case Role::alert: return ACCESSKIT_ROLE_ALERT;
        case Role::splitter: return ACCESSKIT_ROLE_SPLITTER;
        case Role::grid: return ACCESSKIT_ROLE_GRID;
        case Role::image: return ACCESSKIT_ROLE_IMAGE;
    }
    return ACCESSKIT_ROLE_UNKNOWN;
}

namespace {

/// Gives the AccessKit rectangle of a dc_ui rectangle.
accesskit_rect to_rect(const Rect& r) noexcept {
    return accesskit_rect{r.x, r.y, static_cast<f64>(r.x) + r.width, static_cast<f64>(r.y) + r.height};
}

/// Makes the window node: the scale from logical to physical pixels, the title and the children.
accesskit_node* make_window_node(const AccessNode& node, f32 scale, const std::string& title) {
    accesskit_node* n = make_accesskit_node(node);
    accesskit_node_set_transform(n, accesskit_affine_scale(static_cast<f64>(scale)));
    if (node.name.empty() && !title.empty()) {
        accesskit_node_set_label_with_length(n, title.data(), title.size());
    }
    return n;
}

/// Gives the AccessKit tree information of a dc_ui tree: the window is the root.
accesskit_tree_info* make_tree_info() {
    accesskit_tree_info* info = accesskit_tree_info_new(window_access_id);
    accesskit_tree_info_set_toolkit_name(info, "dc_ui");
    return info;
}

/// Gives the dc_ui action of an AccessKit action, or nothing for actions that dc_ui does not do.
std::optional<AccessAction> to_action(accesskit_action action) noexcept {
    switch (action) {
        case ACCESSKIT_ACTION_FOCUS: return AccessAction::focus;
        case ACCESSKIT_ACTION_CLICK: return AccessAction::click;
        case ACCESSKIT_ACTION_INCREMENT: return AccessAction::increment;
        case ACCESSKIT_ACTION_DECREMENT: return AccessAction::decrement;
        case ACCESSKIT_ACTION_SET_VALUE: return AccessAction::set_value;
        case ACCESSKIT_ACTION_SHOW_CONTEXT_MENU: return AccessAction::show_context_menu;
        default: return std::nullopt;
    }
}

/// Adds the bounds, the children, the state and the actions of a dc_ui node to an AccessKit node.
accesskit_node* finish_node(accesskit_node* n, const AccessNode& node);

}  // namespace

/// Makes the AccessKit node of a dc_ui node.
accesskit_node* make_accesskit_node(const AccessNode& node) {
    accesskit_node* n = accesskit_node_new(accesskit_role_of(node.role, node.id));
    if (node.role == Role::label) {
        // AccessKit reads the text of a label from its value, and gives it to the screen reader as the name.
        const std::string& text = node.value.empty() ? node.name : node.value;
        if (!text.empty()) {
            accesskit_node_set_value_with_length(n, text.data(), text.size());
        }
        return finish_node(n, node);
    }
    if (!node.name.empty()) {
        accesskit_node_set_label_with_length(n, node.name.data(), node.name.size());
    }
    if (!node.value.empty()) {
        accesskit_node_set_value_with_length(n, node.value.data(), node.value.size());
    }
    return finish_node(n, node);
}

namespace {

/// Adds the bounds, the children, the state and the actions of a dc_ui node to an AccessKit node.
accesskit_node* finish_node(accesskit_node* n, const AccessNode& node) {
    if (node.id != window_access_id) {
        accesskit_node_set_bounds(n, to_rect(node.bounds));
    }
    if (!node.children.empty()) {
        accesskit_node_set_children(n, node.children.size(), node.children.data());
    }
    if (node.toggled) {
        accesskit_node_set_toggled(n, *node.toggled ? ACCESSKIT_TOGGLED_TRUE : ACCESSKIT_TOGGLED_FALSE);
    }
    if (node.number) {
        accesskit_node_set_numeric_value(n, node.number->value);
        accesskit_node_set_min_numeric_value(n, node.number->min);
        accesskit_node_set_max_numeric_value(n, node.number->max);
        if (node.number->step > 0) {
            accesskit_node_set_numeric_value_step(n, node.number->step);
        }
    }
    if (node.disabled) {
        accesskit_node_set_disabled(n);
    }
    if (node.modal) {
        accesskit_node_set_modal(n);
    }
    if (node.focusable && !node.disabled) {
        accesskit_node_add_action(n, ACCESSKIT_ACTION_FOCUS);
    }
    if (node.clickable && !node.disabled) {
        accesskit_node_add_action(n, ACCESSKIT_ACTION_CLICK);
    }
    if (node.number && !node.disabled) {
        accesskit_node_add_action(n, ACCESSKIT_ACTION_INCREMENT);
        accesskit_node_add_action(n, ACCESSKIT_ACTION_DECREMENT);
        accesskit_node_add_action(n, ACCESSKIT_ACTION_SET_VALUE);
    }
    return n;
}

}  // namespace

/// Makes an AccessKit tree update from a full tree or from changes.
accesskit_tree_update* make_accesskit_update(const AccessUpdate& update, f32 scale, const std::string& title) {
    accesskit_tree_update* u = accesskit_tree_update_with_capacity_and_focus(update.nodes.size(), update.focus);
    if (update.full) {
        accesskit_tree_update_set_tree_info(u, make_tree_info());
    }
    for (const AccessNode& node : update.nodes) {
        accesskit_node* n =
            node.id == window_access_id ? make_window_node(node, scale, title) : make_accesskit_node(node);
        accesskit_tree_update_push_node(u, node.id, n);
    }
    return u;
}

/// Makes the first tree that the adapter gets: only the window node.
accesskit_tree_update* make_accesskit_placeholder(const std::string& title) {
    AccessNode window;
    window.id = window_access_id;
    window.role = Role::none;
    accesskit_tree_update* u = accesskit_tree_update_with_capacity_and_focus(1, window_access_id);
    accesskit_tree_update_set_tree_info(u, make_tree_info());
    accesskit_tree_update_push_node(u, window_access_id, make_window_node(window, 1, title));
    return u;
}

/// The activation handler.
accesskit_tree_update* accesskit_on_activate(void* handlers) {
    auto* h = static_cast<AccessKitHandlers*>(handlers);
    h->channel->activate();
    return make_accesskit_placeholder(h->channel->title());
}

/// The action handler.
void accesskit_on_action(accesskit_action_request* request, void* handlers) {
    auto* h = static_cast<AccessKitHandlers*>(handlers);
    if (const auto action = to_action(request->action); action) {
        AccessRequest r;
        r.target = request->target_node;
        r.action = *action;
        const bool numeric = request->data.has_value && request->data.value.tag == ACCESSKIT_ACTION_DATA_NUMERIC_VALUE;
        if (numeric) {
            r.value = request->data.value.numeric_value;
        }
        // A set_value request with no number, such as new text for a field, is not done yet.
        if (r.action != AccessAction::set_value || numeric) {
            h->channel->request(r);
        }
    }
    accesskit_action_request_free(request);
}

/// The deactivation handler.
void accesskit_on_deactivate(void* handlers) {
    static_cast<AccessKitHandlers*>(handlers)->channel->deactivate();
}

/// The update factory for update_if_active.
accesskit_tree_update* accesskit_make_update(void* data) {
    const auto* d = static_cast<const AccessKitFactoryData*>(data);
    return make_accesskit_update(*d->update, d->scale, d->title);
}

// --- AccessKitAdapter ---------------------------------------------------------------------

#if defined(_WIN32)
using Adapter = accesskit_windows_subclassing_adapter;
#elif defined(ACCESSKIT_MACOS)
using Adapter = accesskit_macos_subclassing_adapter;
#else
using Adapter = accesskit_unix_adapter;
#endif

/// Makes the adapter of the system for a window.
AccessKitAdapter::AccessKitAdapter(void* native, std::shared_ptr<AccessChannel> channel)
    : handlers_(std::make_shared<AccessKitHandlers>(AccessKitHandlers{std::move(channel)})) {
#if defined(_WIN32)
    adapter_ = accesskit_windows_subclassing_adapter_new(static_cast<HWND>(native), accesskit_on_activate,
                                                         handlers_.get(), accesskit_on_action, handlers_.get());
#elif defined(ACCESSKIT_MACOS)
    adapter_ = accesskit_macos_subclassing_adapter_for_window(native, accesskit_on_activate, handlers_.get(),
                                                              accesskit_on_action, handlers_.get());
#else
    (void)native;
    adapter_ = accesskit_unix_adapter_new(accesskit_on_activate, handlers_.get(), accesskit_on_action, handlers_.get(),
                                          accesskit_on_deactivate, handlers_.get());
#endif
}

/// Frees the adapter of the system. After this, AccessKit calls no handler.
AccessKitAdapter::~AccessKitAdapter() {
    auto* a = static_cast<Adapter*>(adapter_);
    if (a == nullptr) {
        return;
    }
#if defined(_WIN32)
    accesskit_windows_subclassing_adapter_free(a);
#elif defined(ACCESSKIT_MACOS)
    accesskit_macos_subclassing_adapter_free(a);
#else
    accesskit_unix_adapter_free(a);
    // The AT-SPI thread of AccessKit can still run a queued activation with the handler data after the free, so the
    // data stays in memory until the program ends. It is a few bytes for each closed window.
    static std::mutex mutex;
    static std::vector<std::shared_ptr<AccessKitHandlers> > retired;
    std::lock_guard lock(mutex);
    retired.push_back(std::move(handlers_));
#endif
}

/// Sends a full tree or changes, when a screen reader reads the window.
void AccessKitAdapter::update(const AccessUpdate& update, f32 scale) {
    auto* a = static_cast<Adapter*>(adapter_);
    if (a == nullptr) {
        return;
    }
    AccessKitFactoryData data{&update, scale, handlers_->channel->title()};
#if defined(_WIN32)
    if (accesskit_windows_queued_events* events =
            accesskit_windows_subclassing_adapter_update_if_active(a, accesskit_make_update, &data)) {
        accesskit_windows_queued_events_raise(events);
    }
#elif defined(ACCESSKIT_MACOS)
    if (accesskit_macos_queued_events* events =
            accesskit_macos_subclassing_adapter_update_if_active(a, accesskit_make_update, &data)) {
        accesskit_macos_queued_events_raise(events);
    }
#else
    accesskit_unix_adapter_update_if_active(a, accesskit_make_update, &data);
#endif
}

/// Tells the adapter that the window got or lost the keyboard focus.
void AccessKitAdapter::set_focused(bool focused) {
    auto* a = static_cast<Adapter*>(adapter_);
    if (a == nullptr) {
        return;
    }
#if defined(_WIN32)
    (void)focused;  // The subclassing adapter sees WM_SETFOCUS and WM_KILLFOCUS by itself.
#elif defined(ACCESSKIT_MACOS)
    if (accesskit_macos_queued_events* events =
            accesskit_macos_subclassing_adapter_update_view_focus_state(a, focused)) {
        accesskit_macos_queued_events_raise(events);
    }
#else
    accesskit_unix_adapter_update_window_focus_state(a, focused);
#endif
}

/// Tells AT-SPI where the window is on the screen.
void AccessKitAdapter::set_window_bounds(Rect outer, Rect inner) {
#if !defined(_WIN32) && !defined(ACCESSKIT_MACOS)
    if (auto* a = static_cast<Adapter*>(adapter_)) {
        accesskit_unix_adapter_set_root_window_bounds(a, to_rect(outer), to_rect(inner));
    }
#else
    (void)outer;
    (void)inner;
#endif
}

}  // namespace dc::ui::detail
