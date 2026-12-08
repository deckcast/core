// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Typing a character by its Unicode code point in hexadecimal. The X11 and Wayland backends start it with
/// Ctrl+Shift+U, as GTK and Qt do: the field shows "u" and the digits as composed text, and Space or Enter puts the
/// character in. The Win32 backend starts it with Alt and the + key of the number pad, and puts the character in when
/// Alt goes up.

#include <cstdint>
#include <string>
#include <string_view>

#include <deckcast/ui/event.hpp>

namespace dc::ui::detail {

/// The state of one code point entry.
class CodePointEntry {
public:
    /// What the backend sends after a key.
    struct Step {
        bool used{false};              ///< The entry used the key. The backend does not send the key event.
        bool has_composition{false};   ///< Send composition.
        CompositionEvent composition;  ///< The prefix and the digits, or empty text to end the composition.
        std::string commit;            ///< The character to send as typed text after the composition, or empty.
    };

    /// The most hexadecimal digits: U+10FFFF has six.
    static constexpr std::size_t max_digits = 6;

    /// Tells if an entry is in progress.
    [[nodiscard]] bool active() const noexcept { return active_; }

    /// Gives the digits typed so far.
    [[nodiscard]] const std::string& digits() const noexcept { return digits_; }

    /// Starts an entry that shows a prefix before the digits.
    Step begin(std::string_view prefix) {
        active_ = true;
        prefix_ = std::string(prefix);
        digits_.clear();
        return shown();
    }

    /// Adds a hexadecimal digit. Other characters and a seventh digit are used and ignored.
    Step digit(char c) {
        if (hex_value(c) >= 0 && digits_.size() < max_digits) {
            digits_ += static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
        }
        return shown();
    }

    /// Removes the last digit. With no digits, it ends the entry.
    Step backspace() {
        if (digits_.empty()) {
            return cancel();
        }
        digits_.pop_back();
        return shown();
    }

    /// Ends the entry and gives the character of the digits. Digits that are not a character give no text.
    Step finish() {
        Step s = cancel();
        const std::uint32_t value = parse(digits_);
        if (value != 0 && value <= 0x10FFFF && !(value >= 0xD800 && value <= 0xDFFF)) {
            s.commit = utf8(value);
        }
        digits_.clear();
        return s;
    }

    /// Ends the entry with no text.
    Step cancel() {
        const bool was = active_;
        active_ = false;
        Step s;
        s.used = true;
        s.has_composition = was;
        return s;
    }

    /// Handles a key event for the Ctrl+Shift+U entry. Ctrl+Shift+U starts it. While it runs, hexadecimal digits
    /// add to it, Backspace removes a digit, Space and Enter put the character in, Esc stops it, and it uses all
    /// other keys.
    Step key(const KeyEvent& k) {
        const auto mods = static_cast<unsigned>(k.modifiers);
        if (!active_) {
            const unsigned want = mod_control | mod_shift;
            if (k.type == KeyType::down && k.character == 'u' && (mods & (want | mod_alt | mod_super)) == want) {
                return begin("u");
            }
            return Step{};
        }
        if (k.type == KeyType::up) {
            Step s;
            s.used = true;
            return s;
        }
        switch (k.key) {
            case Key::enter:
            case Key::space: return finish();
            case Key::escape: return cancel();
            case Key::backspace: return backspace();
            default: break;
        }
        if (hex_value(k.character) >= 0) {
            return digit(k.character);
        }
        if (k.text.size() == 1 && hex_value(k.text[0]) >= 0) {
            return digit(k.text[0]);
        }
        Step s;
        s.used = true;
        return s;
    }

    /// Gives the value of a hexadecimal digit, or -1.
    static int hex_value(char c) noexcept {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    }

private:
    /// Gives the step that shows the prefix and the digits.
    Step shown() const {
        Step s;
        s.used = true;
        s.has_composition = true;
        s.composition.text = prefix_ + digits_;
        s.composition.caret = s.composition.text.size();
        return s;
    }

    /// Gives the value of hexadecimal digits, or 0 for none.
    static std::uint32_t parse(const std::string& digits) noexcept {
        std::uint32_t v = 0;
        for (char c : digits) {
            v = v * 16 + static_cast<std::uint32_t>(hex_value(c));
        }
        return v;
    }

    /// Gives the UTF-8 form of a code point.
    static std::string utf8(std::uint32_t c) {
        std::string out;
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
        return out;
    }

    std::string prefix_;
    std::string digits_;
    bool active_{false};
};

}  // namespace dc::ui::detail
