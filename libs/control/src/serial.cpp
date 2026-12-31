// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/serial.hpp>

#include <charconv>

namespace dc::control {

namespace {

/// Reads the four hexadecimal digits after a mark, or gives 0.
u16 number_after(std::string_view text, std::string_view mark) noexcept {
    u16 value = 0;
    if (const auto at = text.find(mark); at != std::string_view::npos) {
        const auto digits = text.substr(at + mark.size(), 4);
        std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
    }
    return value;
}

}  // namespace

/// The driver of the USB chip writes the text, so the order and the text around the numbers can be different.
UsbIds parse_hardware_id(std::string_view hardware_id) noexcept {
    return {number_after(hardware_id, "VID_"), number_after(hardware_id, "PID_")};
}

}  // namespace dc::control
