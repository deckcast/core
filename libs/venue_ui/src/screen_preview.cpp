// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/screen_preview.hpp>

#include <deckcast/server/live.hpp>
#include <deckcast/venue_ui/quiz_screen.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>
#include <variant>

namespace dc::venue_ui {

namespace {

using client::ZoneAnchor;

// The colors of a screen, which are the same in the dark and the light mode of the program.
constexpr ui::Color black = ui::Color::hex(0x000000);
constexpr ui::Color video_color = ui::Color::hex(0x2B3A67);
constexpr ui::Color window_color = ui::Color::hex(0x0B0B10);
constexpr ui::Color ink = ui::Color::hex(0xFFFFFF);
constexpr ui::Color soft_ink = ui::Color::hex(0x9A9DAC);

/// The shape of a screen.
constexpr f32 screen_shape = 16.0F / 9.0F;

/// Paints one line of text in the middle of a rectangle. A long line gets a smaller size. y is the middle of the line.
void paint_line(ui::Painter& painter, ui::Context& ctx, std::string_view text, const ui::Rect& r, f32 y, f32 size,
                ui::Color color) {
    const f32 widest = r.width * 0.92F;
    const f32 width = ctx.font().shape(text, {size, 700}).width;
    // Whole sizes keep the number of glyph pictures small.
    const f32 fitted = width > widest ? std::max(4.0F, std::floor(size * widest / width)) : size;
    const ui::TextRun& run = ctx.font().shape(text, {fitted, 700});
    painter.draw_text(run, {r.x + (r.width - run.width) / 2, y - run.height() / 2 + run.ascent}, color);
}

/// Joins the words of a line.
std::string text_of(const client::ScreenLyricLine& line) {
    std::string text;
    for (const client::ScreenWord& word : line.words) {
        text += (text.empty() ? "" : " ") + word.text;
    }
    return text;
}

/// Paints the content of one zone.
struct ContentPainter {
    ui::Painter& painter;
    ui::Context& ctx;
    ui::Rect r;

    /// Paints a play sign.
    void operator()(const client::VideoContent& /*video*/) const {
        painter.fill_rect(r, video_color);
        const f32 size = std::min(r.height * 0.14F, 14.0F);
        const f32 x = r.x + r.width / 2;
        const f32 y = r.y + r.height / 2;
        ui::Path sign;
        sign.move_to({x - size * 0.7F, y - size}).line_to({x + size, y}).line_to({x - size * 0.7F, y + size}).close();
        painter.fill_path(sign, ink.with_alpha(0.75F));
    }

    /// Tells the type of the file.
    void operator()(const client::SongFileContent& file) const {
        painter.fill_rect(r, window_color);
        const bool graphics = file.file.value.ends_with(".cdg");
        paint_line(painter, ctx, graphics ? "CD+G" : "Karaoke video", r, r.y + r.height / 2, line_size(), ink);
    }

    /// Paints the first two lines. The first one has the color of the program, as the line that a person sings.
    void operator()(const client::LyricsContent& lyrics) const {
        painter.fill_rect(r, window_color.with_alpha(0.85F));
        const usize count = std::min<usize>(2, lyrics.lines.size());
        for (usize i = 0; i < count; ++i) {
            const f32 y = r.y + r.height * (static_cast<f32>(i) + 1) / (static_cast<f32>(count) + 1);
            paint_line(painter, ctx, text_of(lyrics.lines[i]), r, y, line_size(),
                       i == 0 ? ui::product_color(ctx.theme().product, ui::Mode::dark) : ink);
        }
    }

    /// Paints the title and the text.
    void operator()(const client::TextContent& text) const {
        painter.fill_rect(r, window_color);
        const bool two = !text.text.empty();
        paint_line(painter, ctx, text.title, r, r.y + r.height * (two ? 0.42F : 0.5F), line_size() * 1.3F, ink);
        if (two) {
            paint_line(painter, ctx, text.text, r, r.y + r.height * 0.66F, line_size() * 0.8F, soft_ink);
        }
    }

    /// Paints the same picture as the screen.
    void operator()(const client::QuestionContent& question) const {
        ui::paint_question(painter, ctx, r, question_of(question), time_of(question, server::live_time_ns()));
    }

    /// Gives the size of the text for the height of the zone.
    [[nodiscard]] f32 line_size() const { return std::clamp(std::floor(r.height * 0.14F), 6.0F, 18.0F); }
};

/// Gives the content in one or two words.
struct ContentName {
    /// Names a video.
    std::string operator()(const client::VideoContent& /*video*/) const { return "Video"; }
    /// Names the file of a song.
    std::string operator()(const client::SongFileContent& /*file*/) const { return "Karaoke file"; }
    /// Names the lyrics.
    std::string operator()(const client::LyricsContent& /*lyrics*/) const { return "Lyrics"; }
    /// Gives the title.
    std::string operator()(const client::TextContent& text) const { return text.title; }
    /// Gives the question.
    std::string operator()(const client::QuestionContent& question) const { return "Quiz: " + question.text; }
};

}  // namespace

/// Does the same as the screen player: fits the shape in the area, then moves the picture to its corner.
ui::Rect zone_rect(const client::ZonePlace& place, const ui::Rect& screen, bool alone) noexcept {
    if (alone && place.grow) {
        return screen;
    }
    const auto part = [](f64 value, f32 length) { return static_cast<f32>(value) * length; };
    const ui::Rect area{screen.x + part(place.area.x, screen.width), screen.y + part(place.area.y, screen.height),
                        part(place.area.width, screen.width), part(place.area.height, screen.height)};
    ui::Rect r = area;
    if (const auto shape = static_cast<f32>(place.shape); shape > 0) {
        r.width = std::min(area.width, area.height * shape);
        r.height = r.width / shape;
    }
    if (place.anchor == ZoneAnchor::center) {
        r.x += (area.width - r.width) / 2;
        r.y += (area.height - r.height) / 2;
        return r;
    }
    const f32 margin = part(place.margin, screen.height);
    const bool left = place.anchor == ZoneAnchor::top_left || place.anchor == ZoneAnchor::bottom_left;
    const bool top = place.anchor == ZoneAnchor::top_left || place.anchor == ZoneAnchor::top_right;
    r.x = left ? area.x + margin : area.right() - margin - r.width;
    r.y = top ? area.y + margin : area.bottom() - margin - r.height;
    return r;
}

/// The owner asks for the new picture on the window.
void ScreenPreview::set_zones(std::vector<client::ScreenZone> zones) {
    zones_ = std::move(zones);
}

/// Uses the order of the zones.
std::string ScreenPreview::accessible_value() const {
    std::string text;
    for (const client::ScreenZone& zone : zones_) {
        text += (text.empty() ? "" : ", ") + std::visit(ContentName{}, zone.content);
    }
    return text.empty() ? "Black" : text;
}

/// The height follows the width.
ui::Size ScreenPreview::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, std::floor(available.width / screen_shape)};
}

/// A zone does not paint outside its rectangle.
void ScreenPreview::paint(ui::Painter& painter, ui::Context& ctx) const {
    painter.fill_rect(bounds(), black);
    for (const client::ScreenZone& zone : zones_) {
        const ui::Rect r = zone_rect(zone.place, bounds(), zones_.size() == 1);
        painter.push_clip(r);
        std::visit(ContentPainter{painter, ctx, r}, zone.content);
        painter.pop_clip();
    }
    painter.stroke_rect(bounds(), {ctx.theme().colors.line_strong, 1});
}

}  // namespace dc::venue_ui
