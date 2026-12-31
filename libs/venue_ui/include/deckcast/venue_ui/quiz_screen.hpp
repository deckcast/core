// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Sends the quiz to the screens of the room.

#include <deckcast/base/types.hpp>
#include <deckcast/client/screen_message.hpp>
#include <deckcast/ui/question.hpp>
#include <deckcast/venue_ui/quiz_picture.hpp>

#include <functional>
#include <optional>

namespace dc::venue_ui {

/// Gives a picture as a content for a screen. The two times are the same moment: in milliseconds since 1970, and on the
/// shared clock (server::live_time_ns()).
[[nodiscard]] client::QuestionContent content_of(const QuizPicture& picture, s64 now_ms, s64 now_ns);

/// Gives the question of a content for ui::paint_question().
[[nodiscard]] ui::Question question_of(const client::QuestionContent& content);

/// Gives the time of a content for ui::paint_question(), at a time of the shared clock.
[[nodiscard]] ui::QuestionTime time_of(const client::QuestionContent& content, s64 now_ns) noexcept;

/// Sends each new picture of the quiz one time. For the UI thread.
class QuizScreen {
public:
    /// Shows a content on the screens, or ends the quiz with no value.
    using Show = std::function<void(std::optional<client::ZoneContent>)>;

    /// Keeps the function.
    explicit QuizScreen(Show show) : show_(std::move(show)) {}

    /// Uses the picture of a time. A picture that is the same as the last one makes no network traffic.
    void update(const std::optional<QuizPicture>& picture, s64 now_ms, s64 now_ns);

    /// Tells if the quiz is on the screens.
    [[nodiscard]] bool active() const noexcept { return last_.has_value(); }

private:
    Show show_;
    std::optional<QuizPicture> last_;
};

}  // namespace dc::venue_ui
