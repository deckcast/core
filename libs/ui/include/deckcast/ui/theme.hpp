// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The design tokens of the DeckCast widget set: colors, sizes and type, in dark and light modes.
/// The values come from the Widget set boards on the DeckCast brand canvas.

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/color.hpp>

namespace dc::ui {

/// The products of the suite. Each product has one accent color.
enum class Product {
    deckcast,  ///< The suite itself: signal orange.
    air,       ///< DeckCast Air: on-air red.
    floor,     ///< DeckCast Floor: stage mint.
    dub,       ///< DeckCast Dub: ember orange.
    label,     ///< DeckCast Label: tag amber.
    vox,       ///< DeckCast Vox: neon magenta.
    roll,      ///< DeckCast Roll: screen cyan.
};

/// The color mode of a theme.
enum class Mode {
    dark,   ///< Dark neutrals with the bright product color.
    light,  ///< Cream and white with the darker ink product color.
};

/// The color tokens of a theme.
struct Palette {
    Color page;           ///< The window background.
    Color surface;        ///< Cards and panels.
    Color control;        ///< The background of buttons, tracks and unlit meter segments.
    Color field;          ///< The background of text fields, check boxes and segmented controls.
    Color line;           ///< Thin borders and dividers.
    Color line_strong;    ///< Control borders.
    Color cap;            ///< The fill of fader caps.
    Color cap_line;       ///< The border of fader caps.
    Color text;           ///< Body text and marks.
    Color text_muted;     ///< Captions and secondary text.
    Color text_disabled;  ///< Text of controls that are not enabled.
    Color accent;         ///< The product color.
    Color on_accent;      ///< Text and marks on the product color.
    Color meter_low;      ///< Level meter segments below the warning level.
    Color meter_mid;      ///< Level meter segments at the warning level.
    Color meter_high;     ///< Level meter segments near full scale.
    Color focus;          ///< The keyboard focus ring.
};

/// The size tokens of a theme, in logical pixels.
struct Metrics {
    f32 radius{6};           ///< Corner radius of buttons and fields.
    f32 card_radius{12};     ///< Corner radius of cards and panels.
    f32 control_height{32};  ///< Height of buttons.
    f32 field_height{34};    ///< Height of text fields and drop-downs.
    f32 padding_x{14};       ///< Space on the left and right of a button label.
    f32 border{1};           ///< Width of control borders.
    f32 focus_width{2};      ///< Width of the keyboard focus ring.
    f32 body_size{14};       ///< Font size of body text and buttons.
    f32 caption_size{13};    ///< Font size of captions.
    f32 small_size{12};      ///< Font size of scale marks.
    f32 heading_size{16};    ///< Font size of card titles.
    f32 display_size{26};    ///< Font size of large readouts, such as the deck time.
};

/// The name of each color of a Palette, to change one color of a theme.
enum class ColorToken {
    page,           ///< Palette::page.
    surface,        ///< Palette::surface.
    control,        ///< Palette::control.
    field,          ///< Palette::field.
    line,           ///< Palette::line.
    line_strong,    ///< Palette::line_strong.
    cap,            ///< Palette::cap.
    cap_line,       ///< Palette::cap_line.
    text,           ///< Palette::text.
    text_muted,     ///< Palette::text_muted.
    text_disabled,  ///< Palette::text_disabled.
    accent,         ///< Palette::accent.
    on_accent,      ///< Palette::on_accent.
    meter_low,      ///< Palette::meter_low.
    meter_mid,      ///< Palette::meter_mid.
    meter_high,     ///< Palette::meter_high.
    focus,          ///< Palette::focus.
};

/// The number of color tokens.
inline constexpr usize color_token_count = 17;

/// Gives the name of a token as the theme files write it, for example "text_muted".
[[nodiscard]] const char* to_string(ColorToken token) noexcept;

/// Finds a token by its name, for example "text_muted". Gives no value for an unknown name.
[[nodiscard]] std::optional<ColorToken> color_token(std::string_view name) noexcept;

/// Gives the color of a token in a palette.
[[nodiscard]] Color& color_of(Palette& palette, ColorToken token) noexcept;

/// Gives the color of a token in a palette.
[[nodiscard]] Color color_of(const Palette& palette, ColorToken token) noexcept;

/// Gives the contrast ratio of two colors as WCAG 2 defines it, from 1 (the same) to 21 (black on white). Alpha is
/// not used.
[[nodiscard]] f64 contrast_ratio(Color a, Color b) noexcept;

/// Colors that replace the colors of a theme. Each token can have a color for both modes, and a color for one
/// mode, which wins over the color for both. A token with no color keeps the color of the layer below.
class ColorOverrides {
public:
    /// Sets the color of a token, for one mode or, with no mode, for both.
    void set(ColorToken token, Color color, std::optional<Mode> mode = std::nullopt) noexcept;

    /// Removes the color of a token, for one mode or, with no mode, the color for both modes.
    void clear(ColorToken token, std::optional<Mode> mode = std::nullopt) noexcept;

    /// Gives the color of a token in a mode: the color for the mode, else the color for both, else no value.
    [[nodiscard]] std::optional<Color> get(ColorToken token, Mode mode) const noexcept;

    /// Gives the color that was set for a token for one mode or, with no mode, for both. No fallback.
    [[nodiscard]] std::optional<Color> stored(ColorToken token, std::optional<Mode> mode) const noexcept;

    /// Tells if no token has a color.
    [[nodiscard]] bool empty() const noexcept;

    /// Puts the colors of a layer above this one: each color that the layer has replaces the color here.
    void merge(const ColorOverrides& above) noexcept;

    /// Replaces the colors of a palette in a mode. When the accent changes and the focus does not, the focus
    /// follows the accent. When the accent changes and on_accent does not, on_accent becomes black or white,
    /// whichever has more contrast with the new accent.
    void apply(Palette& palette, Mode mode) const noexcept;

    /// Compares all colors.
    friend bool operator==(const ColorOverrides& a, const ColorOverrides& b) noexcept = default;

private:
    /// Gives the index of a mode in the arrays: 0 for both, 1 for dark, 2 for light.
    [[nodiscard]] static usize slot(std::optional<Mode> mode) noexcept;

    std::array<std::array<std::optional<Color>, color_token_count>, 3> colors_{};
};

/// A full theme: the colors, the sizes and the product and mode that made it.
struct Theme {
    Product product{Product::deckcast};  ///< The product whose accent the theme uses.
    Mode mode{Mode::dark};               ///< Dark or light.
    Palette colors;                      ///< The color tokens.
    Metrics metrics;                     ///< The size tokens.

    /// Makes the theme for a product and a mode.
    static Theme make(Product product, Mode mode) noexcept;

    /// Makes the theme for a product and a mode, with colors that replace some colors of the theme. Use
    /// load_theme_colors for the colors that the user chose.
    static Theme make(Product product, Mode mode, const ColorOverrides& overrides) noexcept;
};

/// Gives the product color: the bright color for dark mode, or the ink color for light mode.
[[nodiscard]] Color product_color(Product product, Mode mode) noexcept;

/// Gives the English name of a product, for example "Floor".
[[nodiscard]] const char* to_string(Product product) noexcept;

}  // namespace dc::ui
