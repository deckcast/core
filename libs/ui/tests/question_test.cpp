// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/question.hpp>

#include <deckcast/ui/root.hpp>
#include <deckcast/ui/surface.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// Gives a question with four answers.
Question sample() {
    return {"Question 1 of 2", "Name this song", {"One", "Two", "Three", "Four"}, std::nullopt, {}};
}

/// A window with a question that fills it.
struct QuestionWindow {
    /// Shows the question.
    explicit QuestionWindow(Question question)
        : view(root.set_content(std::make_unique<QuestionView>(std::move(question)))) {
        root.layout({640, 360});
    }

    /// Paints the window.
    Image paint() {
        SoftwareSurface surface({640, 360});
        root.paint(surface.begin());
        surface.end();
        return surface.to_image();
    }

    Root root{test::floor_dark()};
    QuestionView& view;
};

/// Checks that the picture changes only at a step of the time, and that the last step shows until the end.
TEST(QuestionView, MovesInSteps) {
    QuestionWindow window(sample());
    window.view.set_time({0, 10, 10});
    (void)window.paint();
    EXPECT_FALSE(window.root.needs_repaint());
    window.view.set_time({0, 9.95, 10});
    EXPECT_FALSE(window.root.needs_repaint());
    window.view.set_time({0, 9.79, 10});
    EXPECT_TRUE(window.root.needs_repaint());
    EXPECT_DOUBLE_EQ(window.view.time().left, 9.8);
    window.view.set_time({0, 0.01, 10});
    EXPECT_GT(window.view.time().left, 0);
    window.view.set_time({0, -3, 10});
    EXPECT_EQ(window.view.time().left, 0);
}

/// Checks that the count-down moves with the seconds, and that it shows no answer.
TEST(QuestionView, KeepsTheQuestionBack) {
    QuestionWindow window(sample());
    window.view.set_time({2.9, 10, 10});
    EXPECT_EQ(window.view.time().opens_in, 3);
    const Image waiting = window.paint();
    window.view.set_time({2.1, 10, 10});
    EXPECT_FALSE(window.root.needs_repaint());
    window.view.set_time({0, 10, 10});
    const Image open = window.paint();
    // A point in the first box, left of its text. One unit is 40 pixels.
    EXPECT_EQ(open.at(30, 230), choice_color(0));
    EXPECT_NE(waiting.at(30, 230), choice_color(0));
}

/// Checks that only the right answer keeps its color.
TEST(QuestionView, ShowsTheRightAnswer) {
    Question question = sample();
    question.right = 1;
    question.counts = {3, 14, 0, 1};
    QuestionWindow window(question);
    const Image image = window.paint();
    EXPECT_NE(image.at(30, 230), choice_color(0));
    EXPECT_EQ(image.at(330, 230), choice_color(1));
    window.view.set_question(question);
    EXPECT_FALSE(window.root.needs_repaint());
    EXPECT_EQ(window.view.accessible_name(), "Name this song");
}

/// Checks that a text that is much too long, an empty area and a question with no answers cause no fault.
TEST(QuestionView, AcceptsBadInput) {
    Question question = sample();
    question.text = std::string(3000, 'w');
    question.choices = {std::string(2000, 'm'), ""};
    question.right = 7;
    QuestionWindow window(question);
    (void)window.paint();
    window.view.set_question({});
    (void)window.paint();
    window.root.layout({0, 0});
    (void)window.paint();
}

}  // namespace
}  // namespace dc::ui
