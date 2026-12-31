// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/quiz_screen.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue_ui {

/// The shared clock starts at an unknown time, so an early moment can be before its zero. A screen refuses it.
client::QuestionContent content_of(const QuizPicture& picture, s64 now_ms, s64 now_ns) {
    const auto on_clock = [&](s64 ms) { return ms == 0 ? 0 : std::max<s64>(1, now_ns + (ms - now_ms) * 1'000'000); };
    client::QuestionContent content;
    content.title = picture.question.title;
    content.text = picture.question.text;
    content.choices = picture.question.choices;
    content.opens_ns = on_clock(picture.opens_ms);
    content.closes_ns = on_clock(picture.closes_ms);
    if (picture.question.right) {
        content.right = static_cast<u32>(*picture.question.right);
        std::ranges::transform(picture.question.counts, std::back_inserter(content.counts),
                               [](s64 count) { return static_cast<u32>(count); });
    }
    return content;
}

/// Copies the texts.
ui::Question question_of(const client::QuestionContent& content) {
    ui::Question question{content.title, content.text, content.choices, std::nullopt, {}};
    if (content.right) {
        question.right = *content.right;
        question.counts.assign(content.counts.begin(), content.counts.end());
    }
    return question;
}

/// Uses seconds.
ui::QuestionTime time_of(const client::QuestionContent& content, s64 now_ns) noexcept {
    const auto seconds = [](s64 ns) { return static_cast<f64>(ns) / 1e9; };
    return {seconds(content.opens_ns - now_ns), seconds(content.closes_ns - now_ns),
            seconds(content.closes_ns - content.opens_ns)};
}

/// The times on the shared clock are calculated one time for each picture. A new calculation each time gives a small
/// difference, and thus a new message.
void QuizScreen::update(const std::optional<QuizPicture>& picture, s64 now_ms, s64 now_ns) {
    if (picture == last_) {
        return;
    }
    last_ = picture;
    show_(picture ? std::optional<client::ZoneContent>(content_of(*picture, now_ms, now_ns)) : std::nullopt);
}

}  // namespace dc::venue_ui
