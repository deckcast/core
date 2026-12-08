// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "xkb_keyboard.hpp"

#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <array>
#include <cstdlib>

#include "dead_keys.hpp"

namespace dc::ui::detail {

namespace {

/// Changes an xkb key symbol to a Key.
Key map_key(xkb_keysym_t sym) noexcept {
    switch (sym) {
        case XKB_KEY_Tab:
        case XKB_KEY_ISO_Left_Tab: return Key::tab;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: return Key::enter;
        case XKB_KEY_space: return Key::space;
        case XKB_KEY_Escape: return Key::escape;
        case XKB_KEY_Left:
        case XKB_KEY_KP_Left: return Key::left;
        case XKB_KEY_Right:
        case XKB_KEY_KP_Right: return Key::right;
        case XKB_KEY_Up:
        case XKB_KEY_KP_Up: return Key::up;
        case XKB_KEY_Down:
        case XKB_KEY_KP_Down: return Key::down;
        case XKB_KEY_Home:
        case XKB_KEY_KP_Home: return Key::home;
        case XKB_KEY_End:
        case XKB_KEY_KP_End: return Key::end;
        case XKB_KEY_Prior:
        case XKB_KEY_KP_Prior: return Key::page_up;
        case XKB_KEY_Next:
        case XKB_KEY_KP_Next: return Key::page_down;
        case XKB_KEY_BackSpace: return Key::backspace;
        case XKB_KEY_Delete:
        case XKB_KEY_KP_Delete: return Key::del;
        case XKB_KEY_F10: return Key::f10;
        case XKB_KEY_Menu: return Key::menu;
        default: return Key::other;
    }
}

/// Tells if UTF-8 text is printable: not empty and not a control character.
bool printable(const std::string& text) noexcept {
    if (text.empty()) {
        return false;
    }
    const auto c = static_cast<unsigned char>(text[0]);
    return c >= 0x20 && c != 0x7F;
}

/// Gives the locale for the compose table: LC_ALL, LC_CTYPE or LANG, as the C library reads them.
const char* compose_locale() noexcept {
    for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        const char* v = std::getenv(name);
        if (v != nullptr && v[0] != '\0') {
            return v;
        }
    }
    return "C";
}

}  // namespace

/// Makes the context and the compose state. The C locale has no compose table, so it uses the one of C.UTF-8.
XkbKeyboard::XkbKeyboard() : context_(xkb_context_new(XKB_CONTEXT_NO_FLAGS)) {
    if (context_ == nullptr) {
        return;
    }
    for (const char* locale : {compose_locale(), "C.UTF-8", "en_US.UTF-8"}) {
        compose_table_ = xkb_compose_table_new_from_locale(context_, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
        if (compose_table_ != nullptr) {
            break;
        }
    }
    if (compose_table_ != nullptr) {
        compose_ = xkb_compose_state_new(compose_table_, XKB_COMPOSE_STATE_NO_FLAGS);
    }
}

/// Frees all xkbcommon objects.
XkbKeyboard::~XkbKeyboard() {
    xkb_compose_state_unref(compose_);
    xkb_compose_table_unref(compose_table_);
    xkb_state_unref(state_);
    xkb_keymap_unref(keymap_);
    xkb_context_unref(context_);
}

/// Replaces the key map and the state.
bool XkbKeyboard::set_keymap(std::string_view text) {
    if (context_ == nullptr) {
        return false;
    }
    // The compositor sends the map with a final NUL byte, which xkbcommon must not read.
    while (!text.empty() && text.back() == '\0') {
        text.remove_suffix(1);
    }
    xkb_keymap* map = xkb_keymap_new_from_buffer(context_, text.data(), text.size(), XKB_KEYMAP_FORMAT_TEXT_V1,
                                                 XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (map == nullptr) {
        return false;
    }
    xkb_state* state = xkb_state_new(map);
    if (state == nullptr) {
        xkb_keymap_unref(map);
        return false;
    }
    xkb_state_unref(state_);
    xkb_keymap_unref(keymap_);
    keymap_ = map;
    state_ = state;
    return true;
}

/// Loads a key map from the evdev rules with a layout and a variant.
bool XkbKeyboard::set_keymap_names(const char* layout, const char* variant) {
    if (context_ == nullptr) {
        return false;
    }
    xkb_rule_names names{};
    names.rules = "evdev";
    names.model = "pc105";
    names.layout = layout;
    names.variant = variant;
    xkb_keymap* map = xkb_keymap_new_from_names(context_, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (map == nullptr) {
        return false;
    }
    char* text = xkb_keymap_get_as_string(map, XKB_KEYMAP_FORMAT_TEXT_V1);
    xkb_keymap_unref(map);
    if (text == nullptr) {
        return false;
    }
    const bool ok = set_keymap(text);
    std::free(text);
    return ok;
}

/// Stores the modifier state.
void XkbKeyboard::update_modifiers(std::uint32_t depressed, std::uint32_t latched, std::uint32_t locked,
                                   std::uint32_t group) {
    if (state_ != nullptr) {
        xkb_state_update_mask(state_, depressed, latched, locked, 0, 0, group);
    }
}

/// Reads Shift, Control, Alt and Super from the state.
std::uint8_t XkbKeyboard::modifiers() const noexcept {
    if (state_ == nullptr) {
        return mod_none;
    }
    unsigned int m = mod_none;
    /// Tells if a named modifier is active.
    const auto on = [this](const char* name) {
        return xkb_state_mod_name_is_active(state_, name, XKB_STATE_MODS_EFFECTIVE) > 0;
    };
    if (on(XKB_MOD_NAME_SHIFT)) {
        m |= mod_shift;
    }
    if (on(XKB_MOD_NAME_CTRL)) {
        m |= mod_control;
    }
    if (on(XKB_MOD_NAME_ALT)) {
        m |= mod_alt;
    }
    if (on(XKB_MOD_NAME_LOGO)) {
        m |= mod_super;
    }
    return static_cast<std::uint8_t>(m);
}

/// Drops a pending compose sequence.
bool XkbKeyboard::reset_compose() noexcept {
    if (compose_ != nullptr) {
        xkb_compose_state_reset(compose_);
    }
    const bool was = composing_;
    composing_ = false;
    return was;
}

/// Gives the key event, and the composition of a dead key or a Compose sequence.
KeyOutput XkbKeyboard::key(std::uint32_t evdev_code, bool down) {
    KeyOutput out;
    out.key.type = down ? KeyType::down : KeyType::up;
    if (state_ == nullptr) {
        out.has_key = false;
        return out;
    }
    // xkbcommon key codes are the evdev codes plus 8, as in X11.
    const xkb_keycode_t code = evdev_code + 8;
    const xkb_keysym_t sym = xkb_state_key_get_one_sym(state_, code);
    out.key.key = map_key(sym);
    out.key.modifiers = modifiers();
    // The symbol of the first level of the key gives the character for shortcuts, as on the other systems.
    const xkb_keysym_t* syms = nullptr;
    const xkb_layout_index_t layout = xkb_state_key_get_layout(state_, code);
    if (xkb_keymap_key_get_syms_by_level(keymap_, code, layout, 0, &syms) > 0) {
        const xkb_keysym_t plain = syms[0];
        if ((plain >= XKB_KEY_a && plain <= XKB_KEY_z) || (plain >= XKB_KEY_0 && plain <= XKB_KEY_9)) {
            out.key.character = static_cast<char>(plain);
        }
    }
    if (!down) {
        return out;
    }
    out.repeats = xkb_keymap_key_repeats(keymap_, code) != 0;

    /// Gives the UTF-8 text that the key makes with the current modifiers.
    const auto key_text = [this, code]() {
        std::array<char, 64> buffer{};
        const int n = xkb_state_key_get_utf8(state_, code, buffer.data(), buffer.size());
        std::string text(buffer.data(), static_cast<std::size_t>(std::max(n, 0)));
        return printable(text) ? text : std::string{};
    };

    if (compose_ == nullptr || xkb_compose_state_feed(compose_, sym) == XKB_COMPOSE_FEED_IGNORED) {
        // A modifier key, or no compose table: the key does not change a compose sequence.
        out.key.text = key_text();
        return out;
    }
    switch (xkb_compose_state_get_status(compose_)) {
        case XKB_COMPOSE_COMPOSING: {
            // The key went into a sequence: show the accent of the first dead key, and send no key event.
            out.has_key = false;
            if (!composing_) {
                composing_ = true;
                const char* accent = dead_key_accent(sym);
                out.has_composition = true;
                out.composition.text = accent != nullptr ? accent : "";
                out.composition.caret = out.composition.text.size();
            }
            return out;
        }
        case XKB_COMPOSE_COMPOSED: {
            std::array<char, 64> buffer{};
            const int n = xkb_compose_state_get_utf8(compose_, buffer.data(), buffer.size());
            out.key.text.assign(buffer.data(), static_cast<std::size_t>(std::max(n, 0)));
            xkb_compose_state_reset(compose_);
            out.has_composition = composing_;
            composing_ = false;
            return out;
        }
        case XKB_COMPOSE_CANCELLED:
            // A sequence that the table does not have: drop it and the key, as other toolkits do.
            xkb_compose_state_reset(compose_);
            out.has_composition = composing_;
            composing_ = false;
            out.has_key = false;
            return out;
        case XKB_COMPOSE_NOTHING: break;
    }
    out.key.text = key_text();
    return out;
}

}  // namespace dc::ui::detail
