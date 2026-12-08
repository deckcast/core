// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Changes Wayland key codes to dc_ui key events with xkbcommon. It keeps the key map of the compositor, the state of
/// the modifier keys and the state of dead keys and Compose sequences. The Wayland backend uses it, and the tests use
/// it with a key map from names.

#include <cstdint>
#include <string>
#include <string_view>

#include <deckcast/ui/event.hpp>

struct xkb_context;
struct xkb_keymap;
struct xkb_state;
struct xkb_compose_table;
struct xkb_compose_state;

namespace dc::ui::detail {

/// The events that one key press or release gives.
struct KeyOutput {
    bool has_composition{false};   ///< Send composition before the key event.
    CompositionEvent composition;  ///< The composed text: the accent of a dead key, or empty to end it.
    bool has_key{true};            ///< Send key. It is false when the key only went into a compose sequence.
    KeyEvent key;                  ///< The key event.
    bool repeats{false};           ///< The key repeats while it is held.
};

/// A keyboard with an xkbcommon key map, its state and a compose state.
class XkbKeyboard {
public:
    /// Makes the xkbcommon context and the compose table of the locale of the user.
    XkbKeyboard();
    /// Frees the key map, the states and the context.
    ~XkbKeyboard();
    XkbKeyboard(const XkbKeyboard&) = delete;
    XkbKeyboard& operator=(const XkbKeyboard&) = delete;

    /// Loads a key map in the text format that the compositor sends. Returns false when xkbcommon cannot read it.
    bool set_keymap(std::string_view text);

    /// Loads a key map from a layout and a variant, for example "us" and "intl". Returns false on failure.
    bool set_keymap_names(const char* layout, const char* variant);

    /// Tells if a key map is loaded.
    [[nodiscard]] bool ready() const noexcept { return state_ != nullptr; }

    /// Stores the modifier state that the compositor sends.
    void update_modifiers(std::uint32_t depressed, std::uint32_t latched, std::uint32_t locked, std::uint32_t group);

    /// Gives the modifier keys that are held now.
    [[nodiscard]] std::uint8_t modifiers() const noexcept;

    /// Gives the events for a press or a release of an evdev key code, as Wayland sends it.
    [[nodiscard]] KeyOutput key(std::uint32_t evdev_code, bool down);

    /// Drops a dead key or Compose sequence. Gives true when one was pending, so that the window can end the
    /// composition.
    bool reset_compose() noexcept;

private:
    xkb_context* context_{nullptr};
    xkb_keymap* keymap_{nullptr};
    xkb_state* state_{nullptr};
    xkb_compose_table* compose_table_{nullptr};
    xkb_compose_state* compose_{nullptr};
    bool composing_{false};
};

}  // namespace dc::ui::detail
