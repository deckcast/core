// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The quiz question for the screens of a room: a count-down, the question, two to four answers in colored boxes, and
/// later the right answer with the number of guests for each one.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

#include <optional>
#include <string>
#include <vector>

namespace dc::ui {

/// A question and its answers.
struct Question {
    std::string title;                 ///< The small text at the top, for example "Question 3 of 10".
    std::string text;                  ///< The question.
    std::vector<std::string> choices;  ///< Two to four answers.
    std::optional<usize> right;        ///< The index of the right answer. No value keeps it a secret.
    std::vector<s64> counts;           ///< The number of guests for each answer. It shows with the right answer.

    /// Compares all members.
    [[nodiscard]] bool operator==(const Question&) const = default;
};

/// The time of a question, in seconds.
struct QuestionTime {
    f64 opens_in{0.0};  ///< The time before the question opens. While it is more than 0, only a count-down shows.
    f64 left{0.0};      ///< The time to answer that is left.
    f64 full{0.0};      ///< The full time to answer. 0 shows no bar.
};

/// Gives the color of the answer with an index. The phones of the guests use the same four color families.
[[nodiscard]] Color choice_color(usize index) noexcept;

/// Paints a question in a rectangle. All sizes follow the size of the rectangle, so that a small preview and a full
/// screen look the same.
void paint_question(Painter& painter, Context& ctx, const Rect& r, const Question& question, const QuestionTime& time);

/// Shows a question.
///
/// Call set_time() on each frame. It asks for a repaint only when the picture changes, 5 times in a second at most.
class QuestionView : public Widget {
public:
    /// The number of repaints in one second while the time runs.
    static constexpr f64 steps_per_second = 5.0;

    /// Makes the view with a question.
    explicit QuestionView(Question question = {}) : question_(std::move(question)) {}

    /// Replaces the question.
    void set_question(Question question);
    /// Gives the question.
    [[nodiscard]] const Question& question() const noexcept { return question_; }

    /// Sets the time.
    void set_time(const QuestionTime& time);
    /// Gives the time on the screen, which moves in steps.
    [[nodiscard]] const QuestionTime& time() const noexcept { return time_; }

    /// Gives Role::label.
    [[nodiscard]] Role role() const noexcept override { return Role::label; }
    /// Gives the question.
    [[nodiscard]] std::string accessible_name() const override { return question_.text; }

protected:
    /// Takes the full width with the shape 16:9.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the question.
    void paint(Painter& painter, Context& ctx) const override;

private:
    Question question_;
    QuestionTime time_;
};

}  // namespace dc::ui
