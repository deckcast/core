// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/lyrics.hpp>
#include <deckcast/ui/root.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

constexpr float pad_y = 18;     ///< Space above the current line and below the dots.
constexpr float line_gap = 6;   ///< Space between the current line and the next line.
constexpr float dots_gap = 14;  ///< Space between the next line and the dots.
constexpr float dot_radius = 3.5f;
constexpr float dot_step = 14;  ///< Distance between the centers of two dots.

/// Gives the style of the current line: large, heavy and a little wide, as the display type of the brand.
TextStyle current_style(const Theme& t) noexcept {
    return {t.metrics.display_size + 2, 800, 112};
}

/// Gives the style of the next line.
TextStyle next_style(const Theme& t) noexcept {
    return {std::round(t.metrics.body_size * 1.45f), 400};
}

}  // namespace

/// Makes a word with its start time.
LyricWord::LyricWord(std::string word, double at) : text(std::move(word)), start(at) {}

/// Makes a line from timed words.
LyricLine::LyricLine(std::vector<LyricWord> line_words, double line_end)
    : words(std::move(line_words)), end(line_end) {}

/// Makes a line from a text, with the words spread at equal times from start to end.
LyricLine LyricLine::from_text(const std::string& text, double start, double end) {
    std::vector<std::string> parts;
    std::istringstream in(text);
    for (std::string w; in >> w;) {
        parts.push_back(std::move(w));
    }
    std::vector<LyricWord> words;
    const double step = parts.empty() ? 0 : (end - start) / static_cast<double>(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        words.emplace_back(std::move(parts[i]), start + step * static_cast<double>(i));
    }
    return LyricLine(std::move(words), end);
}

/// Gives the words with one space between them.
std::string LyricLine::text() const {
    std::string out;
    for (const LyricWord& w : words) {
        if (!out.empty()) {
            out += ' ';
        }
        out += w.text;
    }
    return out;
}

/// Makes a lyrics display.
LyricsView::LyricsView(std::vector<LyricLine> lines) : lines_(std::move(lines)) {}

/// Replaces the lines.
void LyricsView::set_lines(std::vector<LyricLine> lines) {
    lines_ = std::move(lines);
    current_ = -1;
    sung_ = 0;
    dots_ = 0;
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Finds the line to show, the sung words and the count-down at a time. The line that started last stays until its
/// end plus the hold time. After that, the next line shows with no sung words, and with the count-down when it
/// comes after a pause.
void LyricsView::set_time(double seconds) {
    int current = -1;
    std::size_t sung = 0;
    int dots = 0;
    if (!lines_.empty()) {
        const auto it = std::upper_bound(lines_.begin(), lines_.end(), seconds,
                                         [](double t, const LyricLine& l) { return t < l.start(); });
        const auto started = static_cast<int>(it - lines_.begin()) - 1;
        if (started >= 0 && seconds <= lines_[static_cast<std::size_t>(started)].end + hold) {
            current = started;
            for (const LyricWord& w : lines_[static_cast<std::size_t>(started)].words) {
                if (w.start <= seconds) {
                    ++sung;
                }
            }
        } else if (it != lines_.end()) {
            current = started + 1;
            const double previous_end = started >= 0 ? lines_[static_cast<std::size_t>(started)].end : 0.0;
            const double remaining = it->start() - seconds;
            if (it->start() - previous_end >= pause && remaining <= countdown) {
                dots = std::clamp(static_cast<int>(countdown - std::floor(remaining)), 1, 4);
            }
        }
    }
    if (current != current_ || sung != sung_ || dots != dots_) {
        current_ = current;
        sung_ = sung;
        dots_ = dots;
        if (root() != nullptr) {
            root()->context().invalidate();
        }
    }
}

/// Gives the text of the current line.
std::string LyricsView::accessible_name() const {
    return current_ >= 0 ? lines_[static_cast<std::size_t>(current_)].text() : std::string{};
}

/// Gives the height of the two lines and the dots.
Size LyricsView::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    const float h1 = ctx.font().shape("Hg", current_style(t)).height();
    const float h2 = ctx.font().shape("Hg", next_style(t)).height();
    return {std::max(240.0f, available.width),
            std::ceil(pad_y + h1 + line_gap + h2 + dots_gap + 2 * dot_radius + pad_y)};
}

/// Paints the box, the current line with the sung words lit, the next line and the count-down dots. A line that is
/// too wide gets a smaller size, down to 60 percent.
void LyricsView::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    painter.fill_rect(b, t.colors.page, 10);
    const float room = b.width - 40;
    TextStyle big = current_style(t);
    const TextStyle small = next_style(t);
    const float h1 = ctx.font().shape("Hg", big).height();
    const float a1 = ctx.font().shape("Hg", big).ascent;
    const float h2 = ctx.font().shape("Hg", small).height();
    const float a2 = ctx.font().shape("Hg", small).ascent;
    const float block = h1 + line_gap + h2 + dots_gap + 2 * dot_radius;
    const float top = b.y + std::round((b.height - block) / 2);

    if (current_ >= 0) {
        const LyricLine& line = lines_[static_cast<std::size_t>(current_)];
        const std::string text = line.text();
        const float full = ctx.font().shape(text, big).width;
        if (full > room && full > 0) {
            big.size = std::max(big.size * 0.6f, std::floor(big.size * room / full));
        }
        // Draw the sung words and the rest as two runs, so that each has one color.
        std::string sung;
        std::string rest;
        for (std::size_t i = 0; i < line.words.size(); ++i) {
            std::string& part = i < sung_ ? sung : rest;
            if (!part.empty() || (i >= sung_ && !sung.empty())) {
                part += ' ';
            }
            part += line.words[i].text;
        }
        const float width = ctx.font().shape(text, big).width;
        const float x = b.x + std::round((b.width - std::min(width, room)) / 2);
        const float sung_w = sung.empty() ? 0 : ctx.font().shape(sung, big).width;
        if (!sung.empty()) {
            painter.draw_text(detail::shape_fitted(ctx.font(), sung, big, room), {x, top + a1}, t.colors.accent);
        }
        if (!rest.empty()) {
            painter.draw_text(detail::shape_fitted(ctx.font(), rest, big, std::max(0.0f, room - sung_w)),
                              {x + sung_w, top + a1}, t.colors.text);
        }
        if (static_cast<std::size_t>(current_) + 1 < lines_.size()) {
            const std::string next = lines_[static_cast<std::size_t>(current_) + 1].text();
            const TextRun& run = detail::shape_fitted(ctx.font(), next, small, room);
            const float nx = b.x + std::round((b.width - run.width) / 2);
            painter.draw_text(run, {nx, top + h1 + line_gap + a2}, t.colors.text_muted);
        }
    }
    if (dots_ > 0) {
        const float cy = top + h1 + line_gap + h2 + dots_gap + dot_radius;
        const float cx0 = b.center().x - 1.5f * dot_step;
        for (int i = 0; i < 4; ++i) {
            const Color c = i < dots_ ? t.colors.accent : t.colors.line_strong;
            painter.fill_circle({cx0 + static_cast<float>(i) * dot_step, cy}, dot_radius, c);
        }
    }
}

}  // namespace dc::ui
