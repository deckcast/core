// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/brand.hpp>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/path.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <numbers>
#include <utility>

namespace dc::ui {

namespace {

// The colors of the record. They do not change with the mode: the record is always dark.
constexpr Color kNight = Color::hex(0x0E0F13);
constexpr Color kDeck = Color::hex(0x121318);
constexpr Color kVinyl = Color::hex(0x1C1E25);
constexpr Color kRim = Color::hex(0x3A3E4A);
constexpr Color kGroove = Color::hex(0x2C2F38);
constexpr Color kShine = Color::hex(0x4A4F5C);
constexpr Color kSteel = Color::hex(0x8A8F9C);
constexpr Color kCream = Color::hex(0xF4EFE6);
constexpr Color kSymbolGroove = Color::hex(0x2A2C34);
constexpr Color kSymbolShine = Color::hex(0x40434E);

// The strengths of the three emission shapes.
constexpr std::array<float, 3> kStrength{1.0f, 0.65f, 0.35f};

/// Two numbers of the design, such as the top and the height of a bar.
struct Pair {
    float a{0};  ///< The first number.
    float b{0};  ///< The second number.
};

/// The size of the design grid of the brand canvas. All marks use a 500 by 500 grid.
constexpr float kGrid = 500;

/// Changes points of the 500 by 500 design grid into logical pixels: p = origin + k * point.
struct Grid {
    float ox{0};  ///< The x of grid point 0.
    float oy{0};  ///< The y of grid point 0.
    float k{1};   ///< Logical pixels per grid unit.

    /// Gives the logical position of a grid point.
    [[nodiscard]] Point at(float x, float y) const noexcept { return {ox + x * k, oy + y * k}; }
    /// Gives a grid length in logical pixels.
    [[nodiscard]] float len(float v) const noexcept { return v * k; }
    /// Gives a grid rectangle in logical pixels.
    [[nodiscard]] Rect rect(float x, float y, float w, float h) const noexcept {
        return {ox + x * k, oy + y * k, w * k, h * k};
    }
    /// Gives the grid that the SVG transform "translate(250 250) scale(s) translate(-tx -ty)" makes inside this grid.
    [[nodiscard]] Grid inner(float s, float tx, float ty) const noexcept {
        return {ox + (250 - tx * s) * k, oy + (250 - ty * s) * k, k * s};
    }
};

/// Gives the grid of a square box: grid point (0, 0) at the top left corner of the largest centered square.
Grid grid_for(const Rect& box) {
    const float side = std::min(box.width, box.height);
    return {box.x + (box.width - side) / 2, box.y + (box.height - side) / 2, side / kGrid};
}

/// Gives a color with its alpha multiplied by a strength.
Color faded(Color c, float strength) {
    return c.with_alpha(static_cast<float>(c.a) / 255.0f * strength);
}

/// Gives a round-capped stroke of a grid width.
Stroke round_stroke(const Grid& g, Color c, float width) {
    return Stroke{c, g.len(width), LineCap::round};
}

/// Draws the shared record of the product marks at a center: the disc, the rim, the grooves, the shine, the label
/// and the spindle hole.
void draw_record(Painter& p, const Grid& g, float cx, Color label) {
    const Point c = g.at(cx, 250);
    p.fill_circle(c, g.len(140), kVinyl);
    p.stroke_circle(c, g.len(140), Stroke{kRim, g.len(3)});
    for (const float r : {122.0f, 106.0f, 90.0f, 74.0f}) {
        p.stroke_circle(c, g.len(r), Stroke{kGroove, g.len(2)});
    }
    // The shine: "M118 180 A110 110 0 0 1 172 145" around the center (200, 250).
    p.stroke_arc(c, g.len(108), -139.5f, 34.5f, round_stroke(g, kShine, 6));
    p.fill_circle(c, g.len(52), label);
    p.fill_circle(c, g.len(7), kNight);
}

/// Draws the three emission shapes of a mark, on the right of the record, at a strength from 0 to 1.
void draw_emission(Painter& p, const Grid& g, Mark mark, Color color, float strength = 1.0f) {
    for (std::size_t i = 0; i < kStrength.size(); ++i) {
        const Color c = faded(color, kStrength[i] * strength);
        const float n = static_cast<float>(i);
        switch (mark) {
            case Mark::air: p.stroke_arc(g.at(200, 250), g.len(175 + 35 * n), -45, 90, round_stroke(g, c, 18)); break;
            case Mark::floor: {
                constexpr std::array<Pair, 3> bars{{{165.0f, 170.0f}, {125.0f, 250.0f}, {155.0f, 190.0f}}};
                p.fill_rect(g.rect(350 + 44 * n, bars[i].a, 24, bars[i].b), c, g.len(12));
                break;
            }
            case Mark::ripper: {
                const float x = 356 + 42 * n;
                // One path with a round join, so that the two halves do not overlap at the tip. Two lines would
                // paint the tip twice, which makes a brighter dot on the faded chevrons.
                Path chevron;
                chevron.move_to(g.at(x, 196)).line_to(g.at(x + 36, 250)).line_to(g.at(x, 304));
                p.stroke_path(chevron, round_stroke(g, c, 18));
                break;
            }
            case Mark::label: {
                const float y = 196 + 54 * n;
                p.stroke_line(g.at(358, y), g.at(470 - 28 * n, y), round_stroke(g, c, 18));
                break;
            }
            case Mark::vox: p.fill_circle(g.at(372 + 44 * n, 300 - 62 * n), g.len(19), c); break;
            case Mark::roll: p.fill_rect(g.rect(350 + 38 * n, 230, 32, 40), c, g.len(4)); break;
            case Mark::keep: p.fill_rect(g.rect(322, 177 + 58 * n, 108, 30), c, g.len(15)); break;
            default: return;
        }
    }
}

/// Draws the film can of Roll, with the film strip, its tail, its sprocket holes and the three frames.
void draw_roll(Painter& p, const Grid& g, Color color, Mode mode) {
    const Color strip = mode == Mode::dark ? kCream : kDeck;
    const Color holes = mode == Mode::dark ? kNight : kCream;
    p.fill_rect(g.rect(300, 212, 168, 76), strip);
    Path tail;
    tail.move_to(g.at(466, 212))
        .cubic_to(g.at(488, 212), g.at(494, 196), g.at(497, 168))
        .line_to(g.at(507, 175))
        .cubic_to(g.at(503, 236), g.at(490, 288), g.at(466, 288))
        .close();
    p.fill_path(tail, strip);
    for (int i = 0; i < 8; ++i) {
        const float x = 346.0f + 16.0f * static_cast<float>(i);
        p.fill_rect(g.rect(x, 219, 8, 6), holes, g.len(1.5f));
        p.fill_rect(g.rect(x, 275, 8, 6), holes, g.len(1.5f));
    }
    const Point c = g.at(200, 250);
    p.fill_circle(c, g.len(140), kVinyl);
    p.stroke_circle(c, g.len(140), Stroke{kRim, g.len(3)});
    p.stroke_circle(c, g.len(126), Stroke{kGroove, g.len(4)});
    // Five cut-outs, one at the top and then every 72 degrees.
    for (int i = 0; i < 5; ++i) {
        const double a = (-90.0 + 72.0 * i) * std::numbers::pi / 180.0;
        p.fill_circle(g.at(200 + 80 * static_cast<float>(std::cos(a)), 250 + 80 * static_cast<float>(std::sin(a))),
                      g.len(31), kNight);
    }
    p.fill_circle(c, g.len(34), color);
    p.fill_circle(c, g.len(7), kNight);
    draw_emission(p, g, Mark::roll, color);
}

/// Draws the vault door of Keep, with its three shelves.
void draw_keep(Painter& p, const Grid& g, Color color) {
    draw_emission(p, g, Mark::keep, color);
    const Point c = g.at(200, 250);
    p.fill_circle(c, g.len(140), kVinyl);
    p.stroke_circle(c, g.len(140), Stroke{kRim, g.len(3)});
    // Twelve bolts on a circle of radius 130, from -75 degrees in steps of 30 degrees.
    for (int i = 0; i < 12; ++i) {
        const double a = (-75.0 + 30.0 * i) * std::numbers::pi / 180.0;
        p.fill_circle(g.at(200 + 130 * static_cast<float>(std::cos(a)), 250 + 130 * static_cast<float>(std::sin(a))),
                      g.len(5), kRim);
    }
    p.stroke_circle(c, g.len(116), Stroke{kGroove, g.len(6)});
    // Four handle spokes, with a knob at the end of each.
    for (const auto& [dx, dy] : std::array<Pair, 4>{{{1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}, {-1.0f, -1.0f}}}) {
        p.stroke_line(c, g.at(200 + 58 * dx, 250 + 58 * dy), round_stroke(g, kSteel, 12));
        p.fill_circle(g.at(200 + 60.8f * dx, 250 + 60.8f * dy), g.len(12), kSteel);
    }
    p.fill_circle(c, g.len(38), color);
    p.fill_circle(c, g.len(7), kNight);
}

/// Lowers the case of an ASCII string.
std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return out;
}

/// The word that starts a DeckCast word mark.
constexpr std::string_view kDeckCast = "DeckCast";

/// Gives the text style of a word of the word mark.
TextStyle word_style(float size, float weight) {
    TextStyle s;
    s.size = size;
    s.weight = weight;
    s.width = 125;
    return s;
}

}  // namespace

/// Gives the color of a mark for a mode.
Color mark_color(Mark mark, Mode mode) noexcept {
    const bool dark = mode == Mode::dark;
    switch (mark) {
        case Mark::deckcast: return product_color(Product::deckcast, mode);
        case Mark::air: return product_color(Product::air, mode);
        case Mark::floor: return product_color(Product::floor, mode);
        case Mark::ripper: return product_color(Product::ripper, mode);
        case Mark::label: return product_color(Product::label, mode);
        case Mark::vox: return product_color(Product::vox, mode);
        case Mark::roll: return Color::hex(dark ? 0x1FC7D4 : 0x08717A);
        case Mark::keep: return Color::hex(dark ? 0x9B7BFF : 0x5B3FD1);
        case Mark::core: return kCream;
    }
    return product_color(Product::deckcast, mode);
}

/// Gives the product name of a mark.
const char* to_string(Mark mark) noexcept {
    switch (mark) {
        case Mark::deckcast: return "DeckCast";
        case Mark::air: return "Air";
        case Mark::floor: return "Floor";
        case Mark::ripper: return "Ripper";
        case Mark::label: return "Label";
        case Mark::vox: return "Vox";
        case Mark::roll: return "Roll";
        case Mark::keep: return "Keep";
        case Mark::core: return "core";
    }
    return "DeckCast";
}

/// Gives the mark of a theme product.
Mark mark_for(Product product) noexcept {
    switch (product) {
        case Product::deckcast: return Mark::deckcast;
        case Product::air: return Mark::air;
        case Product::floor: return Mark::floor;
        case Product::ripper: return Mark::ripper;
        case Product::label: return Mark::label;
        case Product::vox: return Mark::vox;
    }
    return Mark::deckcast;
}

/// Finds the mark of a program name. Each word of the name is compared with the product names.
std::optional<Mark> mark_for_name(std::string_view name) noexcept {
    constexpr std::array<Mark, 8> kProducts{Mark::air, Mark::floor, Mark::ripper, Mark::label,
                                            Mark::vox, Mark::roll,  Mark::keep,   Mark::core};
    const std::string text = lower(name);
    bool deckcast = false;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isalnum(static_cast<unsigned char>(text[i])) == 0) {
            ++i;
        }
        std::size_t end = i;
        while (end < text.size() && std::isalnum(static_cast<unsigned char>(text[end])) != 0) {
            ++end;
        }
        const std::string_view word = std::string_view(text).substr(i, end - i);
        for (const Mark m : kProducts) {
            if (word == lower(to_string(m))) {
                return m;
            }
        }
        deckcast = deckcast || word == "deckcast";
        i = end;
    }
    if (deckcast) {
        return Mark::deckcast;
    }
    return std::nullopt;
}

/// Draws the DeckCast symbol: the on-air arcs on both sides of a dark record with an orange label.
void draw_symbol(Painter& p, const Rect& box, Mode mode) {
    const Grid g = grid_for(box);
    const Color color = mark_color(Mark::deckcast, mode);
    const Point c = g.at(250, 250);
    // The inner arcs at full strength, and the outer arcs at half strength.
    for (const auto& [radius, strength] : std::array<Pair, 2>{{{155.0f, 1.0f}, {195.0f, 0.5f}}}) {
        const Stroke s = round_stroke(g, faded(color, strength), 20);
        p.stroke_arc(c, g.len(radius), 140, 80, s);
        p.stroke_arc(c, g.len(radius), -40, 80, s);
    }
    p.fill_circle(c, g.len(112), kDeck);
    for (const float r : {96.0f, 82.0f, 68.0f}) {
        p.stroke_circle(c, g.len(r), Stroke{kSymbolGroove, g.len(2)});
    }
    // The shine: "M182 196 A88 88 0 0 1 226 166" around the center (250, 250).
    p.stroke_arc(c, g.len(87), -141.5f, 35.6f, round_stroke(g, kSymbolShine, 5));
    p.fill_circle(c, g.len(42), color);
    p.fill_circle(c, g.len(6), kDeck);
}

/// Draws a mark in a square box.
void draw_mark(Painter& p, Mark mark, const Rect& box, Mode mode) {
    if (mark == Mark::deckcast) {
        draw_symbol(p, box, mode);
        return;
    }
    const Grid outer = grid_for(box);
    const Color color = mark_color(mark, mode);
    if (mark == Mark::core) {
        // Core has no emission, so its record sits in the middle of the box.
        draw_record(p, outer, 250, color);
        return;
    }
    // The canvas moves the record left and scales the mark to 90 % so that the emission fits.
    const Grid g = outer.inner(0.9f, 266, 250);
    switch (mark) {
        case Mark::roll: draw_roll(p, g, color, mode); break;
        case Mark::keep: draw_keep(p, g, color); break;
        default:
            draw_record(p, g, 200, color);
            draw_emission(p, g, mark, color);
            break;
    }
}

/// Draws the emission shapes of a mark, large and faint, from a record center.
void draw_flourish(Painter& p, Mark mark, Point center, float scale, Mode mode, float strength) {
    const Grid g{center.x - 200 * scale, center.y - 250 * scale, scale};
    draw_emission(p, g, mark, mark_color(mark, mode), strength);
}

/// Gives the record center of a mark drawn in a square box.
Point mark_center(Mark mark, const Rect& box) {
    const Grid outer = grid_for(box);
    if (mark == Mark::deckcast || mark == Mark::core) {
        return outer.at(250, 250);
    }
    return outer.inner(0.9f, 266, 250).at(200, 250);
}

/// Draws the app icon: the mark at 86 % on a dark tile with round corners.
void draw_app_icon(Painter& p, Mark mark, const Rect& box, Mode mode) {
    const Grid g = grid_for(box);
    p.fill_rect(g.rect(0, 0, kGrid, kGrid), kDeck, g.len(110));
    const Grid inner = g.inner(0.86f, 250, 250);
    draw_mark(p, mark, Rect{inner.ox, inner.oy, inner.len(kGrid), inner.len(kGrid)}, mode);
}

// --- BrandMark ---------------------------------------------------------------------------

/// Makes the widget for a mark and a side length.
BrandMark::BrandMark(std::optional<Mark> mark, float side) : mark_(mark), side_(side) {
    set_accessible_name(mark_.has_value() && *mark_ != Mark::deckcast
                            ? std::string("DeckCast ") + to_string(*mark_) + " logo"
                            : std::string("DeckCast logo"));
}

/// Gives the side length in both dimensions.
Size BrandMark::measure_content(Context&, Size) {
    return {side_, side_};
}

/// Paints the mark, or the mark of the theme product.
void BrandMark::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    draw_mark(p, mark_.value_or(mark_for(t.product)), bounds(), t.mode);
}

// --- WordMark ----------------------------------------------------------------------------

/// Makes the word mark for a program name.
WordMark::WordMark(std::string name, float size) : name_(std::move(name)), size_(size) {}

/// Gives the size of the two words.
Size WordMark::measure_content(Context& ctx, Size) {
    const TextRun& run = ctx.font().shape(name_, word_style(size_, 800));
    return {std::ceil(run.width), std::ceil(run.height())};
}

/// Paints "DeckCast" in the text color and the rest of the name in the color of its mark, in the middle of the
/// bounds.
void WordMark::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect b = bounds();
    std::string_view first = name_;
    std::string_view rest;
    if (name_.starts_with(kDeckCast) && name_.size() > kDeckCast.size()) {
        first = std::string_view(name_).substr(0, kDeckCast.size());
        rest = std::string_view(name_).substr(kDeckCast.size());
    }
    // Shape both words first to get the full width. Font::shape can reuse the memory of an earlier run, so keep
    // only the numbers.
    const TextStyle heavy = word_style(size_, 800);
    const TextStyle medium = word_style(size_, 500);
    const TextRun& head = ctx.font().shape(first, heavy);
    const float head_width = head.width;
    const float ascent = head.ascent;
    const float height = head.height();
    const float tail_width = rest.empty() ? 0.0f : ctx.font().shape(rest, medium).width;
    const float x = b.x + (b.width - head_width - tail_width) / 2;
    const float baseline = b.y + (b.height - height) / 2 + ascent;
    p.draw_text(ctx.font().shape(first, heavy), {x, baseline}, t.colors.text);
    if (!rest.empty()) {
        const std::optional<Mark> mark = mark_for_name(name_);
        const Color color = mark.has_value() ? mark_color(*mark, t.mode) : t.colors.accent;
        p.draw_text(ctx.font().shape(rest, medium), {x + head_width, baseline}, color);
    }
}

}  // namespace dc::ui
