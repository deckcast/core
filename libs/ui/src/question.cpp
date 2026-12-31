// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/question.hpp>

#include <deckcast/ui/label.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/text_wrap.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

/// The color of a text on a colored box, which is dark in both modes.
constexpr Color box_ink = Color::hex(0x0E0F13);
/// The color of the text of a wrong answer.
constexpr Color dim_ink = Color::hex(0xE6E8EF);
/// The colors of the answers.
constexpr std::array<u32, 4> choice_colors{0xFF5CC8, 0x4D8DFF, 0xFFC21A, 0x2EE6A6};
/// The opacity of a wrong answer.
constexpr f32 wrong_alpha = 0.22F;

/// Where a text goes in its rectangle.
struct TextPlace {
    Rect r;
    TextAlign align{TextAlign::left};
};

/// Paints a text on some lines in the middle of the height of a rectangle. The size goes down until the text fits.
/// A text that is still too long at the smallest size ends with an ellipsis.
void paint_fitted(Painter& painter, Context& ctx, std::string_view text, TextStyle style, const TextPlace& place,
                  usize most_lines, Color color) {
    const f32 smallest = style.size * 0.5F;
    std::vector<TextLine> lines = wrap_text(ctx.font(), text, style, place.r.width);
    while (lines.size() > most_lines && style.size > smallest) {
        style.size *= 0.88F;
        lines = wrap_text(ctx.font(), text, style, place.r.width);
    }
    const usize count = std::min(lines.size(), most_lines);
    const f32 step = style.size * 1.15F;
    f32 y = place.r.y + (place.r.height - step * static_cast<f32>(count)) / 2;
    for (usize i = 0; i < count; ++i) {
        const usize end = i + 1 == count ? text.size() : lines[i].end;
        const TextRun& run =
            detail::shape_fitted(ctx.font(), text.substr(lines[i].begin, end - lines[i].begin), style, place.r.width);
        const f32 free = place.r.width - run.width;
        const f32 x = place.r.x + (place.align == TextAlign::center  ? free / 2
                                   : place.align == TextAlign::right ? free
                                                                     : 0.0F);
        painter.draw_text(run, {x, detail::baseline_in({x, y, run.width, step}, run)}, color);
        y += step;
    }
}

/// Paints a check mark in a square.
void paint_check(Painter& painter, const Rect& r) {
    Path mark;
    mark.move_to({r.x, r.y + r.height * 0.55F})
        .line_to({r.x + r.width * 0.36F, r.y + r.height * 0.88F})
        .line_to({r.x + r.width, r.y + r.height * 0.14F});
    painter.stroke_path(mark, {box_ink, r.width * 0.2F});
}

/// Paints the box of one answer. u is a sixteenth of the width of the picture.
void paint_choice(Painter& painter, Context& ctx, const Question& question, usize index, const Rect& box, f32 u) {
    const bool shown = question.right.has_value();
    const bool right = shown && *question.right == index;
    const bool dim = shown && !right;
    const Color ink = dim ? dim_ink : box_ink;
    painter.fill_rect(box, dim ? choice_color(index).with_alpha(wrong_alpha) : choice_color(index), 0.2F * u);
    Rect text{box.x + 0.4F * u, box.y, box.width - 0.8F * u, box.height};
    if (right) {
        paint_check(painter, {text.x, box.y + (box.height - 0.6F * u) / 2, 0.6F * u, 0.6F * u});
        text.x += 0.9F * u;
        text.width -= 0.9F * u;
    }
    if (shown && index < question.counts.size()) {
        const f32 width = 1.2F * u;
        paint_fitted(painter, ctx, std::to_string(question.counts[index]), {0.7F * u, 800, 100, true},
                     {{text.right() - width, box.y, width, box.height}, TextAlign::right}, 1, ink);
        text.width -= width + 0.2F * u;
    }
    paint_fitted(painter, ctx, question.choices[index], {0.66F * u, 700}, {text}, 2, ink);
}

/// Gives a time in whole seconds. The last part of a second counts as one, so that 0 shows only at the end.
std::string seconds_text(f64 seconds) {
    return std::to_string(static_cast<s64>(std::ceil(std::max(0.0, seconds) - 1e-6)));
}

}  // namespace

/// An index that is too high starts again at the first color.
Color choice_color(usize index) noexcept {
    return Color::hex(choice_colors[index % choice_colors.size()]);
}

/// Uses a picture of 16 × 9 units in the middle of the rectangle, and fills the rest with the background. The colors
/// are those of the dark mode, because a screen of a room is always dark.
void paint_question(Painter& painter, Context& ctx, const Rect& r, const Question& question, const QuestionTime& time) {
    const Palette colors = Theme::make(ctx.theme().product, Mode::dark).colors;
    painter.fill_rect(r, colors.page);
    const f32 u = std::min(r.width / 16, r.height / 9);
    if (u <= 0) {
        return;
    }
    const Point origin{r.x + (r.width - 16 * u) / 2, r.y + (r.height - 9 * u) / 2};
    const auto area = [&](f32 x, f32 y, f32 width, f32 height) {
        return Rect{origin.x + x * u, origin.y + y * u, width * u, height * u};
    };
    if (time.opens_in > 0) {
        paint_fitted(painter, ctx, question.title, {0.7F * u, 700}, {area(1, 1.6F, 14, 1.2F), TextAlign::center}, 1,
                     colors.text_muted);
        paint_fitted(painter, ctx, seconds_text(time.opens_in), {3.2F * u, 800, 112, true},
                     {area(1, 2.8F, 14, 3.6F), TextAlign::center}, 1, colors.accent);
        paint_fitted(painter, ctx, "Get ready to answer on your phone", {0.6F * u, 400},
                     {area(1, 6.4F, 14, 1.2F), TextAlign::center}, 1, colors.text);
        return;
    }
    const bool counting = !question.right && time.full > 0;
    if (counting) {
        const Rect track = area(0.6F, 0.5F, 14.8F, 0.28F);
        painter.fill_rect(track, colors.control, track.height / 2);
        const auto part = static_cast<f32>(std::clamp(time.left / time.full, 0.0, 1.0));
        if (part > 0) {
            // A bar that is shorter than its height is not a correct shape.
            const f32 width = std::max(track.height, track.width * part);
            painter.fill_rect({track.x, track.y, width, track.height}, colors.accent, track.height / 2);
        }
        paint_fitted(painter, ctx, time.left > 0 ? seconds_text(time.left) : "Time is up", {0.7F * u, 800, 100, true},
                     {area(10.4F, 1, 5, 0.9F), TextAlign::right}, 1, colors.text);
    }
    paint_fitted(painter, ctx, question.title, {0.5F * u, 600}, {area(0.6F, 1, 9.6F, 0.9F)}, 1, colors.text_muted);
    paint_fitted(painter, ctx, question.text, {1.0F * u, 800, 108}, {area(0.6F, 1.9F, 14.8F, 2.8F), TextAlign::center},
                 3, colors.text);
    const usize rows = (question.choices.size() + 1) / 2;
    const f32 height = rows > 1 ? 1.7F : 2.4F;
    for (usize i = 0; i < question.choices.size(); ++i) {
        const auto column = static_cast<f32>(i % 2);
        const auto row = static_cast<f32>(i / 2);
        paint_choice(painter, ctx, question, i, area(0.6F + column * 7.5F, 4.9F + row * (height + 0.2F), 7.3F, height),
                     u);
    }
}

/// An equal question needs no repaint.
void QuestionView::set_question(Question question) {
    if (question == question_) {
        return;
    }
    question_ = std::move(question);
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Rounds up, so that the last step shows until the time is over.
void QuestionView::set_time(const QuestionTime& time) {
    const auto step = [](f64 seconds) {
        return std::ceil(std::max(0.0, seconds) * steps_per_second - 1e-6) / steps_per_second;
    };
    // While the guests wait, only the whole seconds of the count-down show.
    const f64 opens_in = std::ceil(std::max(0.0, time.opens_in) - 1e-6);
    const QuestionTime next{opens_in, opens_in > 0 || question_.right ? 0.0 : step(time.left), time.full};
    if (next.opens_in == time_.opens_in && next.left == time_.left && next.full == time_.full) {
        return;
    }
    time_ = next;
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// The height follows the width.
Size QuestionView::measure_content(Context& /*ctx*/, Size available) {
    return {available.width, std::floor(available.width * 9 / 16)};
}

/// Uses the full bounds.
void QuestionView::paint(Painter& painter, Context& ctx) const {
    paint_question(painter, ctx, bounds(), question_, time_);
}

}  // namespace dc::ui
