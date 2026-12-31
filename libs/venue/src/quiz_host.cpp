// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz_host.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue {

/// The song goes on after the answer, but not when it would tell the answer of a lyric question.
Result<void> QuizHost::load(const QuizQuestion& question) {
    if (player_ == nullptr || question.clip.track == 0) {
        return {};
    }
    PlayItem item;
    item.track = question.clip.track;
    item.title = question.clip.title;
    item.artist = question.clip.artist;
    item.from_ms = question.clip.from_ms;
    item.to_ms = question.kind == QuizKind::lyric ? question.clip.to_ms : 0;
    auto loaded = player_->load(item);
    has_song_ = loaded.ok();
    return loaded;
}

/// A song of a singer or of the DJ stays.
void QuizHost::stop_song(s64 fade_ms) {
    if (std::exchange(has_song_, false)) {
        player_->stop(fade_ms);
    }
}

/// Loads before it writes, so that a file that does not open changes nothing. The fade of a sound device can end a
/// little late, and a player does not load a song while it plays.
Result<void> QuizHost::ask(NightId night, QuizQuestionId question, s64 now_ms) {
    if (question_ && question_->state == QuizState::asked) {
        return fail(ErrorCode::conflict, "The guests answer a question now.");
    }
    auto plan = store_.plan(night);
    if (!plan) {
        return plan.error();
    }
    const QuizQuestion* found = plan.value().question(question);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "The question is not in the night.");
    }
    has_song_ = std::exchange(fades_, false) || has_song_;
    stop_song(0);
    if (auto loaded = load(*found); !loaded) {
        return loaded;
    }
    const s64 opens_ms = now_ms + (question_ ? times_.ready_ms : times_.first_ms);
    if (auto asked = store_.ask(night, question, opens_ms); !asked) {
        stop_song(0);
        return asked;
    }
    question_ = *found;
    question_->state = QuizState::asked;
    question_->opens_ms = opens_ms;
    question_->closes_ms = opens_ms + found->answer_ms;
    opened_ = false;
    return {};
}

/// Uses the plan of the store, because a person can add questions during a round.
Result<void> QuizHost::ask_next(NightId night, QuizRoundId round, s64 now_ms) {
    auto plan = store_.plan(night);
    if (!plan) {
        return plan.error();
    }
    const QuizQuestion* next = plan.value().next_in(round);
    return next != nullptr ? ask(night, next->id, now_ms)
                           : fail(ErrorCode::not_found, "The round has no more questions.");
}

/// Each call does one step.
Result<QuizStep> QuizHost::update(s64 now_ms) {
    if (!question_) {
        return QuizStep::none;
    }
    if (question_->state == QuizState::asked) {
        if (!opened_ && now_ms >= question_->opens_ms) {
            opened_ = true;
            if (has_song_) {
                if (auto plays = player_->play(); !plays) {
                    (void)skip(now_ms);
                    return plays.error();
                }
            }
            return QuizStep::opened;
        }
        if (now_ms < question_->closes_ms) {
            return QuizStep::none;
        }
        const auto shown = show_answer(now_ms);
        return shown ? Result<QuizStep>(QuizStep::shown) : shown.error();
    }
    if (paused_) {
        next_ms_ = std::max(next_ms_, now_ms + times_.fade_ms);
        return QuizStep::none;
    }
    if (now_ms >= next_ms_ - times_.fade_ms) {
        fades_ = fades_ || has_song_;
        stop_song(times_.fade_ms);
    }
    return now_ms >= next_ms_ ? go_on(now_ms) : Result<QuizStep>(QuizStep::none);
}

/// Has the same order as update(). The end of the song comes before the next question.
std::optional<s64> QuizHost::due_ms() const noexcept {
    if (!question_) {
        return std::nullopt;
    }
    if (question_->state == QuizState::asked) {
        return opened_ ? question_->closes_ms : question_->opens_ms;
    }
    if (paused_) {
        return std::nullopt;
    }
    return has_song_ ? next_ms_ - times_.fade_ms : next_ms_;
}

/// Forgets the question after an error, so that the error does not come again with each call.
Result<QuizStep> QuizHost::go_on(s64 now_ms) {
    const auto asked = ask_next(question_->night, question_->round, now_ms);
    fades_ = false;
    if (asked) {
        return QuizStep::asked;
    }
    question_.reset();
    return asked.error().code == ErrorCode::not_found ? Result<QuizStep>(QuizStep::finished) : asked.error();
}

/// Tests the copy of this object.
Result<void> QuizHost::need_asked() const {
    return question_ && question_->state == QuizState::asked ? Result<void>{}
                                                             : fail(ErrorCode::conflict, "No question is asked now.");
}

/// A conflict tells that a different program ended the question. Then this object goes on too.
Result<void> QuizHost::show_answer(s64 now_ms) {
    if (auto ok = need_asked(); !ok) {
        return ok;
    }
    auto shown = store_.show_answer(question_->night, question_->id, now_ms);
    if (!shown && shown.error().code != ErrorCode::conflict) {
        return shown;
    }
    question_->state = QuizState::shown;
    question_->closes_ms = std::min(question_->closes_ms, now_ms);
    next_ms_ = now_ms + times_.show_ms;
    return shown;
}

/// The store tests the time.
Result<void> QuizHost::add_time(s64 by_ms, s64 now_ms) {
    if (auto ok = need_asked(); !ok) {
        return ok;
    }
    auto added = store_.add_time(question_->night, question_->id, by_ms, now_ms);
    if (added) {
        question_->closes_ms += by_ms;
    }
    return added;
}

/// The next call of update() asks the next question.
Result<void> QuizHost::skip(s64 now_ms) {
    if (auto ok = need_asked(); !ok) {
        return ok;
    }
    if (auto skipped = store_.skip(question_->night, question_->id); !skipped) {
        return skipped;
    }
    stop_song(0);
    question_->state = QuizState::skipped;
    next_ms_ = now_ms;
    return {};
}

/// Stops the sound also when the database gives an error.
Result<void> QuizHost::stop() {
    fades_ = false;
    stop_song(times_.fade_ms);
    const auto last = std::exchange(question_, std::nullopt);
    return last && last->state == QuizState::asked ? store_.skip(last->night, last->id) : Result<void>{};
}

}  // namespace dc::venue
