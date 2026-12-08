// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The lyrics display of Vox: the line to sing, lit word by word, the next line below it, and a count-down before a
/// line that comes after a pause.

#include <cstddef>
#include <string>
#include <vector>

#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// One word of a lyrics line, with the time when the singer starts it.
struct LyricWord {
    /// Makes a word with its start time in seconds.
    LyricWord(std::string word, double at);

    std::string text;  ///< The word, without spaces.
    double start;      ///< The time when the word starts, in seconds from the start of the song.
};

/// One line of lyrics.
struct LyricLine {
    /// Makes a line from timed words. The line ends at end, in seconds.
    LyricLine(std::vector<LyricWord> line_words, double line_end);

    /// Makes a line from a text, with the words spread at equal times from start to end.
    [[nodiscard]] static LyricLine from_text(const std::string& text, double start, double end);

    /// Gives the start of the first word, or the end for a line with no words.
    [[nodiscard]] double start() const noexcept { return words.empty() ? end : words.front().start; }

    /// Gives the words with one space between them.
    [[nodiscard]] std::string text() const;

    std::vector<LyricWord> words;  ///< The words in order.
    double end;                    ///< The time when the line ends, in seconds.
};

/// Shows the lyrics of a song at a time. The current line is large, and the sung words are in the product color.
/// The next line is below it in a muted color. Before a line that comes after a pause, four dots count down the
/// last four seconds.
///
/// Call set_time on each frame with the play position of the song. It does only a binary search and asks for a
/// repaint only when a word or a dot changes.
class LyricsView : public Widget {
public:
    /// Makes a lyrics display with lines in time order.
    explicit LyricsView(std::vector<LyricLine> lines = {});

    /// Replaces the lines. They must be in time order.
    void set_lines(std::vector<LyricLine> lines);

    /// Sets the play position in seconds.
    void set_time(double seconds);

    /// Gives the index of the line that shows large, or -1 when there is none.
    [[nodiscard]] int current_line() const noexcept { return current_; }

    /// Gives the number of words of the current line that are sung or being sung.
    [[nodiscard]] std::size_t sung_words() const noexcept { return sung_; }

    /// Gives the number of lit count-down dots, from 0 to 4. It is 0 when no count-down shows.
    [[nodiscard]] int countdown_dots() const noexcept { return dots_; }

    /// The time before a line after a pause when the count-down starts, in seconds.
    static constexpr double countdown = 4.0;
    /// The pause before a line that gets a count-down, in seconds.
    static constexpr double pause = 6.0;
    /// The time that a line stays after its end when no line follows at once, in seconds.
    static constexpr double hold = 0.75;

    /// Gives Role::label.
    [[nodiscard]] Role role() const noexcept override { return Role::label; }
    /// Gives the text of the current line.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the height of the two lines and the dots.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the box, the lines and the dots.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::vector<LyricLine> lines_;
    int current_{-1};
    std::size_t sung_{0};
    int dots_{0};
};

}  // namespace dc::ui
