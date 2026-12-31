// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_screen.hpp>

#include <gtest/gtest.h>

#include <optional>
#include <variant>
#include <vector>

namespace {

using namespace dc::venue_ui;
namespace client = dc::client;
namespace ui = dc::ui;

/// Gives a picture that opens at 10 s and closes at 25 s.
QuizPicture sample() {
    return {{"Question 1 of 2", "Name it", {"A", "B"}, std::nullopt, {}}, 10'000, 25'000};
}

/// Checks that a screen gets the same times back on its clock.
TEST(QuizScreen, MovesTheTimesToTheSharedClock) {
    const auto content = content_of(sample(), 8000, 500'000'000'000);
    EXPECT_EQ(question_of(content), sample().question);
    const auto time = time_of(content, 501'000'000'000);
    EXPECT_NEAR(time.opens_in, 1.0, 1e-9);
    EXPECT_NEAR(time.left, 16.0, 1e-9);
    EXPECT_NEAR(time.full, 15.0, 1e-9);
}

/// Checks that a screen accepts a question that opened before the shared clock started.
TEST(QuizScreen, AcceptsAnOldTime) {
    const auto content = content_of(sample(), 20'000, 5'000'000'000);
    EXPECT_GT(content.opens_ns, 0);
    const auto read = client::read_screen_message(client::to_message(client::ScreenLayout{1, {{{}, content}}, {}}));
    ASSERT_TRUE(read.ok());
    EXPECT_NEAR(time_of(content, 5'000'000'000).left, 5.0, 1e-9);
}

/// Checks that the right answer comes with the numbers, and that a winner has no time.
TEST(QuizScreen, SendsTheRightAnswer) {
    QuizPicture picture = sample();
    picture.opens_ms = picture.closes_ms = 0;
    picture.question.right = 1;
    picture.question.counts = {2, 5};
    const auto content = content_of(picture, 8000, 500'000'000'000);
    EXPECT_EQ(question_of(content), picture.question);
    EXPECT_EQ(time_of(content, 500'000'000'000).full, 0.0);
}

/// Checks that an equal picture is sent one time only.
TEST(QuizScreen, SendsOnlyChanges) {
    std::vector<bool> sent;
    QuizScreen screen([&sent](const std::optional<client::ZoneContent>& quiz) { sent.push_back(quiz.has_value()); });
    screen.update(std::nullopt, 0, 0);
    EXPECT_FALSE(screen.active());
    screen.update(sample(), 8000, 500);
    screen.update(sample(), 8100, 777);
    EXPECT_TRUE(screen.active());
    screen.update(std::nullopt, 9000, 900);
    EXPECT_EQ(sent, (std::vector<bool>{true, false}));
}

}  // namespace
