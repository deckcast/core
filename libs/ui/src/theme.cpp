// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/theme.hpp>

namespace dc::ui {

/// Gives the product color: the bright color for dark mode, or the ink color for light mode.
Color product_color(Product product, Mode mode) noexcept {
    const bool dark = mode == Mode::dark;
    switch (product) {
        case Product::deckcast: return Color::hex(dark ? 0xFF5A1F : 0xC23A0A);
        case Product::air: return Color::hex(dark ? 0xFF3B5C : 0xD11F45);
        case Product::floor: return Color::hex(dark ? 0x2EE6A6 : 0x0B7A57);
        case Product::ripper: return Color::hex(dark ? 0x4D8DFF : 0x2457C8);
        case Product::label: return Color::hex(dark ? 0xFFC21A : 0x8A5E00);
        case Product::vox: return Color::hex(dark ? 0xFF5CC8 : 0xB01E86);
    }
    return Color::hex(0xFF5A1F);
}

/// Gives the English name of a product, for example "Floor".
const char* to_string(Product product) noexcept {
    switch (product) {
        case Product::deckcast: return "DeckCast";
        case Product::air: return "Air";
        case Product::floor: return "Floor";
        case Product::ripper: return "Ripper";
        case Product::label: return "Label";
        case Product::vox: return "Vox";
    }
    return "DeckCast";
}

/// Makes the theme for a product and a mode.
Theme Theme::make(Product product, Mode mode) noexcept {
    Theme t;
    t.product = product;
    t.mode = mode;
    Palette& c = t.colors;
    // The meter colors stay bright in both modes, as on the light boards.
    c.meter_low = Color::hex(0x2EE6A6);
    c.meter_mid = Color::hex(0xFFC21A);
    c.meter_high = Color::hex(0xFF3B5C);
    c.accent = product_color(product, mode);
    if (mode == Mode::dark) {
        c.page = Color::hex(0x0E0F13);         // Night
        c.surface = Color::hex(0x121318);      // Deck
        c.control = Color::hex(0x1C1E25);      // Vinyl
        c.field = Color::hex(0x0E0F13);        // Night
        c.line = Color::hex(0x2C2F38);         // Groove
        c.line_strong = Color::hex(0x3A3E4A);  //
        c.cap = Color::hex(0x3A3E4A);
        c.cap_line = Color::hex(0x555A66);
        c.text = Color::hex(0xF4EFE6);  // Cream
        c.text_muted = Color::hex(0xA9A59C);
        c.text_disabled = Color::hex(0x6A6862);
        c.on_accent = Color::hex(0x0E0F13);
    } else {
        c.page = Color::hex(0xF4EFE6);  // Cream
        c.surface = Color::hex(0xFFFFFF);
        c.control = Color::hex(0xEFE9DE);
        c.field = Color::hex(0xFBF9F5);
        c.line = Color::hex(0xE2DACB);
        c.line_strong = Color::hex(0xC9C0AF);
        c.cap = Color::hex(0xFFFFFF);
        c.cap_line = Color::hex(0xC9C0AF);
        c.text = Color::hex(0x121318);
        c.text_muted = Color::hex(0x5B5A57);
        c.text_disabled = Color::hex(0x8C877E);
        c.on_accent = Color::hex(0xFFFFFF);
    }
    c.focus = c.accent;
    return t;
}

}  // namespace dc::ui
