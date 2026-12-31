// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/formats/akai_text.hpp"

#include <algorithm>

namespace dc::formats {
namespace {

/// The characters of the code, from code 0.
constexpr std::string_view kCode = "0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ#+-.";
constexpr u8 kSpace = 10;

/// Gives the code of a character.
u8 code_of(char c) noexcept {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    } else if (c == '_') {
        c = '-';
    }
    const auto at = kCode.find(c);
    return at == std::string_view::npos ? kSpace : static_cast<u8>(at);
}

}  // namespace

/// Maps each code to its character.
std::string akai_text(std::span<const u8> code) {
    std::string text;
    for (const u8 c : code) {
        text += c < kCode.size() ? kCode[c] : '_';
    }
    return text;
}

/// Maps the first 12 characters to their codes.
std::array<u8, kAkaiNameChars> akai_code(std::string_view name) noexcept {
    std::array<u8, kAkaiNameChars> out{};
    out.fill(kSpace);
    const usize n = std::min(name.size(), out.size());
    std::transform(name.begin(), name.begin() + static_cast<std::ptrdiff_t>(n), out.begin(), code_of);
    return out;
}

/// Goes through the code, so that both families give the same characters.
std::string akai_ascii_name(std::string_view name) {
    const auto code = akai_code(name.substr(0, kAkaiS900NameChars));
    return akai_text(std::span(code).first(kAkaiS900NameChars));
}

}  // namespace dc::formats
