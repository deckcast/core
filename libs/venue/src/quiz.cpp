// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz.hpp>

#include <algorithm>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace dc::venue {

namespace {

/// Finds a row by its ID, or gives nullptr.
template <class Row>
const Row* find_row(const std::vector<Row>& rows, s64 id) noexcept {
    const auto found = std::ranges::find(rows, id, &Row::id);
    return found != rows.end() ? &*found : nullptr;
}

/// Sorts the players with a number of points, the best one first, and gives each one the place.
template <class Points, class SetPlace>
void rank(std::vector<QuizPlace>& places, Points points, SetPlace set_place) {
    std::ranges::sort(places, [&](const QuizPlace& a, const QuizPlace& b) {
        const s64 first = -points(a);
        const s64 second = -points(b);
        return std::tie(first, a.name, a.phone) < std::tie(second, b.name, b.phone);
    });
    s64 place = 0;
    for (usize i = 0; i < places.size(); ++i) {
        if (i == 0 || points(places[i]) != points(places[i - 1])) {
            place = static_cast<s64>(i) + 1;
        }
        set_place(places[i], place);
    }
}

/// Gives the index of the round from which the points count.
usize first_round(const QuizPlan& plan) noexcept {
    for (usize i = plan.rounds.size(); i-- > 0;) {
        if (plan.rounds[i].from_zero && std::ranges::any_of(plan.questions_of(plan.rounds[i].id), [](const auto& q) {
                return q.state == QuizState::shown;
            })) {
            return i;
        }
    }
    return 0;
}

}  // namespace

/// The state in the database does not change when the time is over, so the times decide.
QuizPhase QuizQuestion::phase(s64 now_ms) const noexcept {
    switch (state) {
        case QuizState::asked:
            return now_ms < opens_ms ? QuizPhase::get_ready : now_ms < closes_ms ? QuizPhase::open : QuizPhase::time_up;
        case QuizState::shown: return QuizPhase::shown;
        case QuizState::ready:
        case QuizState::skipped: break;
    }
    return QuizPhase::waiting;
}

/// A night has few rounds.
const QuizRound* QuizPlan::round(QuizRoundId id) const noexcept {
    return find_row(rounds, id);
}

/// A night has some tens of questions.
const QuizQuestion* QuizPlan::question(QuizQuestionId id) const noexcept {
    return find_row(questions, id);
}

/// The questions of a round are together.
std::span<const QuizQuestion> QuizPlan::questions_of(QuizRoundId round) const noexcept {
    const auto first = std::ranges::find(questions, round, &QuizQuestion::round);
    const auto last = std::find_if(first, questions.end(), [round](const auto& q) { return q.round != round; });
    return {first, last};
}

/// The store permits only one.
const QuizQuestion* QuizPlan::asked() const noexcept {
    const auto found = std::ranges::find(questions, QuizState::asked, &QuizQuestion::state);
    return found != questions.end() ? &*found : nullptr;
}

/// A question that was skipped after the start goes away at once, and the one before it comes back.
const QuizQuestion* QuizPlan::on_screen(s64 now_ms) const noexcept {
    const QuizQuestion* last = asked();
    if (last != nullptr) {
        return last;
    }
    for (const QuizQuestion& q : questions) {
        if (q.state == QuizState::shown && now_ms < q.closes_ms + quiz_stays_ms &&
            (last == nullptr || q.opens_ms > last->opens_ms)) {
            last = &q;
        }
    }
    return last;
}

/// The host can ask the questions in a different order, so this is not always the one after the last.
const QuizQuestion* QuizPlan::next_in(QuizRoundId round) const noexcept {
    const auto all = questions_of(round);
    const auto found = std::ranges::find(all, QuizState::ready, &QuizQuestion::state);
    return found != all.end() ? &*found : nullptr;
}

/// The number of players is small.
const QuizPlace* QuizTable::of(PhoneId phone) const noexcept {
    const auto found = std::ranges::find(places, phone, &QuizPlace::phone);
    return found != places.end() ? &*found : nullptr;
}

/// More time from the host gives half of the points, so that the first answers keep their advantage.
s64 points_of(const QuizRound& round, const QuizQuestion& question, const QuizAnswer& answer) noexcept {
    if (answer.choice != question.right) {
        return 0;
    }
    if (!round.faster_more || question.answer_ms <= 0) {
        return full_points;
    }
    const s64 used_ms = std::clamp<s64>(answer.at_ms - question.opens_ms, 0, question.answer_ms);
    return full_points - full_points / 2 * used_ms / question.answer_ms;
}

/// Goes one time through the answers. The places before the last question come from the points without it.
QuizTable quiz_table(const QuizPlan& plan, std::span<const QuizAnswer> answers, std::span<const QuizPlayer> players) {
    // Which questions count, with their rounds.
    std::unordered_map<QuizQuestionId, std::pair<const QuizQuestion*, const QuizRound*>> counts;
    const QuizQuestion* last = nullptr;
    for (usize i = first_round(plan); i < plan.rounds.size(); ++i) {
        for (const QuizQuestion& q : plan.questions_of(plan.rounds[i].id)) {
            if (q.state == QuizState::shown) {
                counts.emplace(q.id, std::pair(&q, &plan.rounds[i]));
                last = last == nullptr || q.opens_ms > last->opens_ms ? &q : last;
            }
        }
    }
    QuizTable table;
    table.questions = static_cast<s64>(counts.size());

    std::unordered_map<PhoneId, const QuizPlayer*> names;
    for (const QuizPlayer& player : players) {
        names.emplace(player.phone, &player);
    }
    std::unordered_map<PhoneId, usize> rows;
    for (const QuizAnswer& answer : answers) {
        const auto question = counts.find(answer.question);
        const auto player = names.find(answer.phone);
        if (question == counts.end() || player == names.end() || player->second->blocked) {
            continue;
        }
        const auto [row, is_new] = rows.emplace(answer.phone, table.places.size());
        if (is_new) {
            table.places.push_back({answer.phone, player->second->name});
        }
        QuizPlace& place = table.places[row->second];
        const s64 points = points_of(*question->second.second, *question->second.first, answer);
        place.points += points;
        place.right += answer.choice == question->second.first->right ? 1 : 0;
        place.gained += question->second.first == last ? points : 0;
    }
    if (table.questions > 1) {
        rank(
            table.places, [](const QuizPlace& p) { return p.points - p.gained; },
            [](QuizPlace& p, s64 place) { p.moved = place; });
    }
    rank(table.places, [](const QuizPlace& p) { return p.points; }, [](QuizPlace& p, s64 place) { p.place = place; });
    for (QuizPlace& place : table.places) {
        place.moved = place.moved == 0 ? 0 : place.moved - place.place;
    }
    return table;
}

/// An answer with a wrong index counts nowhere.
std::vector<s64> count_choices(const QuizQuestion& question, std::span<const QuizAnswer> answers) {
    std::vector<s64> counts(question.choices.size());
    for (const QuizAnswer& answer : answers) {
        if (answer.question == question.id && answer.choice >= 0 && answer.choice < static_cast<s64>(counts.size())) {
            ++counts[static_cast<usize>(answer.choice)];
        }
    }
    return counts;
}

}  // namespace dc::venue
