// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/text_wrap.hpp>

#include <cmath>

namespace dc::ui {

namespace {

/// The parts of a glyph that wrapping needs. The shaped run is copied, because a later shape call can replace it.
struct Cell {
    std::size_t cluster;  ///< The first byte of the glyph, from the start of the text.
    float x;              ///< The left edge.
    float right;          ///< The right edge: x plus the advance.
};

/// Tells if a byte is a space or a tab.
bool is_space(char c) noexcept {
    return c == ' ' || c == '\t';
}

/// Wraps one paragraph: the text from begin to end, which has no line feed. Adds the lines to out.
void wrap_paragraph(Font& font, std::string_view text, std::size_t begin, std::size_t end, const TextStyle& style,
                    float max_width, std::vector<TextLine>& out) {
    if (begin == end) {
        out.push_back(TextLine{begin, end, end, 0});
        return;
    }
    std::vector<Cell> cells;
    {
        const TextRun& run = font.shape(text.substr(begin, end - begin), style);
        cells.reserve(run.glyphs.size());
        for (const Glyph& g : run.glyphs) {
            cells.push_back(Cell{begin + g.cluster, g.x, g.x + g.advance});
        }
    }
    if (cells.empty()) {
        out.push_back(TextLine{begin, end, end, 0});
        return;
    }

    std::size_t first = 0;            // The first cell of the current line.
    std::size_t break_at = 0;         // The first cell after the last break chance, or 0 for none.
    float break_width = 0;            // The width of the line up to that break chance.
    float content_right = 0;          // The right edge of the last character that is not a space.
    std::size_t content_end = begin;  // The byte after that character.
    /// Gives the first byte of a cell, or the paragraph end.
    const auto byte_of = [&](std::size_t cell) { return cell < cells.size() ? cells[cell].cluster : end; };

    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Cell& c = cells[i];
        const float line_x = cells[first].x;
        const char ch = text[c.cluster];
        if (is_space(ch)) {
            // A space never moves to the next line: it hangs at the end of this one.
            if (i > first && !is_space(text[cells[i - 1].cluster])) {
                break_width = content_right - line_x;
            }
            break_at = i + 1;
            continue;
        }
        if (c.right - line_x > max_width && i > first) {
            std::size_t next = i;
            float width = content_right - line_x;
            std::size_t line_end = content_end;
            if (break_at > first) {
                next = break_at;
                width = break_width;
                line_end = byte_of(break_at);
                // Remove the spaces before the break from the line.
                while (line_end > cells[first].cluster && is_space(text[line_end - 1])) {
                    --line_end;
                }
            }
            out.push_back(TextLine{cells[first].cluster, line_end, byte_of(next), width});
            first = next;
            break_at = 0;
            // The cells from the break to this one are now on the new line.
            const float new_x = cells[first].x;
            content_right = new_x;
            content_end = cells[first].cluster;
            for (std::size_t k = first; k < i; ++k) {
                if (!is_space(text[cells[k].cluster])) {
                    content_right = cells[k].right;
                    content_end = byte_of(k + 1);
                }
            }
        }
        content_right = c.right;
        content_end = byte_of(i + 1);
        if (ch == '-') {
            break_at = i + 1;
            break_width = c.right - cells[first].x;
        }
    }
    const float line_x = cells[first].x;
    std::size_t line_end = content_end;
    if (line_end < cells[first].cluster) {
        line_end = cells[first].cluster;
    }
    out.push_back(
        TextLine{cells[first].cluster, line_end, end, line_end > cells[first].cluster ? content_right - line_x : 0});
}

}  // namespace

/// Breaks a text into lines that fit in max_width.
std::vector<TextLine> wrap_text(Font& font, std::string_view text, const TextStyle& style, float max_width) {
    std::vector<TextLine> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t feed = text.find('\n', start);
        const std::size_t stop = feed == std::string_view::npos ? text.size() : feed;
        std::size_t para_end = stop;
        if (para_end > start && text[para_end - 1] == '\r') {
            --para_end;  // A CR LF pair is one line break.
        }
        wrap_paragraph(font, text, start, para_end, style, max_width, lines);
        if (feed == std::string_view::npos) {
            break;
        }
        lines.back().next = feed + 1;
        start = feed + 1;
    }
    return lines;
}

/// Gives the distance between the baselines of two lines: 1.45 times the font size, on whole pixels.
float line_height(const TextStyle& style) noexcept {
    return std::round(style.size * 1.45f);
}

}  // namespace dc::ui
