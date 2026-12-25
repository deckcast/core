// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/theme.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dc::ui {

namespace {

/// The names of the tokens, in the order of ColorToken.
constexpr std::array<const char*, color_token_count> token_names{
    "page",       "surface",       "control", "field",     "line",      "line_strong", "cap",        "cap_line", "text",
    "text_muted", "text_disabled", "accent",  "on_accent", "meter_low", "meter_mid",   "meter_high", "focus"};

/// Gives the relative luminance of a color as WCAG 2 defines it, from 0 to 1.
f64 luminance(Color c) noexcept {
    /// Gives the linear value of one sRGB channel.
    const auto linear = [](u8 v) {
        const f64 s = static_cast<f64>(v) / 255.0;
        return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
}

}  // namespace

/// Gives the name of a token.
const char* to_string(ColorToken token) noexcept {
    const auto i = static_cast<usize>(token);
    return i < token_names.size() ? token_names[i] : "";
}

/// Finds a token by its name.
std::optional<ColorToken> color_token(std::string_view name) noexcept {
    for (usize i = 0; i < token_names.size(); ++i) {
        if (name == token_names[i]) {
            return static_cast<ColorToken>(i);
        }
    }
    return std::nullopt;
}

/// Gives the color of a token in a palette.
Color& color_of(Palette& p, ColorToken token) noexcept {
    switch (token) {
        case ColorToken::page: return p.page;
        case ColorToken::surface: return p.surface;
        case ColorToken::control: return p.control;
        case ColorToken::field: return p.field;
        case ColorToken::line: return p.line;
        case ColorToken::line_strong: return p.line_strong;
        case ColorToken::cap: return p.cap;
        case ColorToken::cap_line: return p.cap_line;
        case ColorToken::text: return p.text;
        case ColorToken::text_muted: return p.text_muted;
        case ColorToken::text_disabled: return p.text_disabled;
        case ColorToken::accent: return p.accent;
        case ColorToken::on_accent: return p.on_accent;
        case ColorToken::meter_low: return p.meter_low;
        case ColorToken::meter_mid: return p.meter_mid;
        case ColorToken::meter_high: return p.meter_high;
        case ColorToken::focus: return p.focus;
    }
    return p.page;
}

/// Gives the color of a token in a palette.
Color color_of(const Palette& p, ColorToken token) noexcept {
    return color_of(const_cast<Palette&>(p), token);
}

/// Gives the contrast ratio of two colors.
f64 contrast_ratio(Color a, Color b) noexcept {
    const f64 la = luminance(a);
    const f64 lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

/// Gives the index of a mode in the arrays.
usize ColorOverrides::slot(std::optional<Mode> mode) noexcept {
    if (!mode) {
        return 0;
    }
    return *mode == Mode::dark ? 1 : 2;
}

/// Sets the color of a token.
void ColorOverrides::set(ColorToken token, Color color, std::optional<Mode> mode) noexcept {
    colors_[slot(mode)][static_cast<usize>(token)] = color;
}

/// Removes the color of a token.
void ColorOverrides::clear(ColorToken token, std::optional<Mode> mode) noexcept {
    colors_[slot(mode)][static_cast<usize>(token)].reset();
}

/// Gives the color of a token in a mode.
std::optional<Color> ColorOverrides::get(ColorToken token, Mode mode) const noexcept {
    const auto i = static_cast<usize>(token);
    if (const auto& c = colors_[slot(mode)][i]) {
        return c;
    }
    return colors_[0][i];
}

/// Gives the color that was set for a token.
std::optional<Color> ColorOverrides::stored(ColorToken token, std::optional<Mode> mode) const noexcept {
    return colors_[slot(mode)][static_cast<usize>(token)];
}

/// Tells if no token has a color.
bool ColorOverrides::empty() const noexcept {
    for (const auto& row : colors_) {
        for (const auto& c : row) {
            if (c) {
                return false;
            }
        }
    }
    return true;
}

/// Puts the colors of a layer above this one. A color for both modes in the layer above also replaces the colors
/// for one mode here, so that the upper layer wins in both modes.
void ColorOverrides::merge(const ColorOverrides& above) noexcept {
    for (usize i = 0; i < color_token_count; ++i) {
        if (above.colors_[0][i]) {
            colors_[0][i] = above.colors_[0][i];
            colors_[1][i].reset();
            colors_[2][i].reset();
        }
        for (usize m = 1; m < 3; ++m) {
            if (above.colors_[m][i]) {
                colors_[m][i] = above.colors_[m][i];
            }
        }
    }
}

/// Replaces the colors of a palette in a mode.
void ColorOverrides::apply(Palette& palette, Mode mode) const noexcept {
    for (usize i = 0; i < color_token_count; ++i) {
        const auto token = static_cast<ColorToken>(i);
        if (const auto c = get(token, mode)) {
            color_of(palette, token) = *c;
        }
    }
    if (get(ColorToken::accent, mode)) {
        if (!get(ColorToken::focus, mode)) {
            palette.focus = palette.accent;
        }
        if (!get(ColorToken::on_accent, mode)) {
            const Color black = Color::hex(0x0E0F13);
            const Color white = Color::hex(0xFFFFFF);
            palette.on_accent =
                contrast_ratio(palette.accent, black) >= contrast_ratio(palette.accent, white) ? black : white;
        }
    }
}

/// Gives the product color: the bright color for dark mode, or the ink color for light mode.
Color product_color(Product product, Mode mode) noexcept {
    const bool dark = mode == Mode::dark;
    switch (product) {
        case Product::deckcast: return Color::hex(dark ? 0xFF5A1F : 0xC23A0A);
        case Product::air: return Color::hex(dark ? 0xFF3B5C : 0xD11F45);
        case Product::floor: return Color::hex(dark ? 0x2EE6A6 : 0x0B7A57);
        case Product::dub: return Color::hex(dark ? 0xFF7A45 : 0xB9420F);
        case Product::label: return Color::hex(dark ? 0xFFC21A : 0x8A5E00);
        case Product::vox: return Color::hex(dark ? 0xFF5CC8 : 0xB01E86);
        case Product::roll: return Color::hex(dark ? 0x1FC7D4 : 0x08717A);
    }
    return Color::hex(0xFF5A1F);
}

/// Gives the English name of a product, for example "Floor".
const char* to_string(Product product) noexcept {
    switch (product) {
        case Product::deckcast: return "DeckCast";
        case Product::air: return "Air";
        case Product::floor: return "Floor";
        case Product::dub: return "Dub";
        case Product::label: return "Label";
        case Product::vox: return "Vox";
        case Product::roll: return "Roll";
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

/// Makes the theme for a product and a mode, then replaces the colors that the overrides have.
Theme Theme::make(Product product, Mode mode, const ColorOverrides& overrides) noexcept {
    Theme t = make(product, mode);
    overrides.apply(t.colors, mode);
    return t;
}

}  // namespace dc::ui
