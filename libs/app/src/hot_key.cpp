// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/hot_key.hpp>

#include <algorithm>
#include <array>

namespace dc::app {

namespace {

/// The text of a named key. The first entry of a key is the text that the menus show.
struct KeyName {
    ui::Key key;
    std::string_view name;
};

constexpr std::array kKeyNames{
    KeyName{ui::Key::tab, "Tab"},
    KeyName{ui::Key::enter, "Enter"},
    KeyName{ui::Key::space, "Space"},
    KeyName{ui::Key::escape, "Esc"},
    KeyName{ui::Key::left, "Left"},
    KeyName{ui::Key::right, "Right"},
    KeyName{ui::Key::up, "Up"},
    KeyName{ui::Key::down, "Down"},
    KeyName{ui::Key::home, "Home"},
    KeyName{ui::Key::end, "End"},
    KeyName{ui::Key::page_up, "Page Up"},
    KeyName{ui::Key::page_down, "Page Down"},
    KeyName{ui::Key::backspace, "Backspace"},
    KeyName{ui::Key::del, "Delete"},
    KeyName{ui::Key::del, "Del"},
    KeyName{ui::Key::f10, "F10"},
};

/// The text of a modifier key, in the order of the menus.
struct ModifierName {
    u8 bit;
    std::string_view name;
};

constexpr std::array kModifierNames{
    ModifierName{ui::mod_control, "Ctrl"},
    ModifierName{ui::mod_alt, "Alt"},
    ModifierName{ui::mod_shift, "Shift"},
};

/// The modifiers that a hot key uses. The backend of macOS can also set mod_super for the Command key.
constexpr u8 kHotKeyModifiers = ui::mod_control | ui::mod_alt | ui::mod_shift;

/// Gives the lower-case form of an ASCII letter.
constexpr char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Compares two ASCII texts without case.
bool same_text(std::string_view a, std::string_view b) noexcept {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return lower(x) == lower(y); });
}

/// Tells if a character is a lower-case letter or a digit.
constexpr bool is_key_character(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

}  // namespace

/// Reads the modifiers up to the last plus sign, then the key.
std::optional<HotKey> parse_hot_key(std::string_view text) {
    HotKey out;
    while (true) {
        const usize plus = text.find('+');
        if (plus == std::string_view::npos) {
            break;
        }
        const std::string_view part = text.substr(0, plus);
        const auto it = std::find_if(kModifierNames.begin(), kModifierNames.end(),
                                     [part](const ModifierName& m) { return same_text(m.name, part); });
        if (it == kModifierNames.end() || (out.modifiers & it->bit) != 0) {
            return std::nullopt;
        }
        out.modifiers = static_cast<u8>(out.modifiers | it->bit);
        text.remove_prefix(plus + 1);
    }
    if (text.size() == 1 && is_key_character(lower(text.front()))) {
        out.character = lower(text.front());
        return out;
    }
    for (const KeyName& k : kKeyNames) {
        if (same_text(k.name, text)) {
            out.key = k.key;
            return out;
        }
    }
    return std::nullopt;
}

/// Writes the modifiers, then the key.
std::string to_string(const HotKey& hot_key) {
    if (hot_key.empty()) {
        return {};
    }
    std::string out;
    for (const ModifierName& m : kModifierNames) {
        if ((hot_key.modifiers & m.bit) != 0) {
            out.append(m.name).push_back('+');
        }
    }
    if (hot_key.character != 0) {
        const char c = hot_key.character;
        out.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
        return out;
    }
    const auto it =
        std::find_if(kKeyNames.begin(), kKeyNames.end(), [&](const KeyName& k) { return k.key == hot_key.key; });
    if (it != kKeyNames.end()) {
        out.append(it->name);
    }
    return out;
}

/// Uses the character of a letter or digit key, else the named key.
HotKey hot_key_of(const ui::KeyEvent& event) noexcept {
    HotKey out;
    if (is_key_character(event.character)) {
        out.character = event.character;
    } else {
        out.key = event.key;
    }
    out.modifiers = event.modifiers & kHotKeyModifiers;
    return out;
}

}  // namespace dc::app
