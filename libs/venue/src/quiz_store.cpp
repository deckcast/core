// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/quiz_store.hpp>

#include "checks.hpp"

#include <deckcast/db/read_rows.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace dc::venue {

namespace {

using db::Batch;
using db::enum_value;

/// The entity of all the changes.
constexpr std::string_view quiz_entity = "quiz";

constexpr const char* no_round = "The round is not in the night.";
constexpr const char* no_question = "The question is not in the night.";

constexpr std::string_view round_columns =
    "SELECT id, night_id, place_number, title, faster_more, from_zero FROM venue_quiz_round ";
constexpr std::string_view question_columns =
    "SELECT id, night_id, round_id, place_number, kind, question_text, choice_1, choice_2, choice_3, choice_4, "
    "right_choice, track_id, song_title, song_artist, from_ms, to_ms, answer_ms, state, opens_ms, closes_ms "
    "FROM venue_quiz_question ";
constexpr std::string_view answer_columns = "SELECT question_id, phone_id, choice, at_ms FROM venue_quiz_answer ";

/// Reads a round from a row of round_columns.
QuizRound read_round(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1),      s.column_int(2),
            s.column_text(3), s.column_int(4) != 0, s.column_int(5) != 0};
}

/// Reads a question from a row of question_columns. An empty answer is not there.
QuizQuestion read_question_row(const db::Statement& s) {
    QuizQuestion q;
    q.id = s.column_int(0);
    q.night = s.column_int(1);
    q.round = s.column_int(2);
    q.position = s.column_int(3);
    q.kind = db::column_enum<QuizKind>(s, 4);
    q.text = s.column_text(5);
    for (int i = 0; i < static_cast<int>(max_choices); ++i) {
        if (std::string choice = s.column_text(6 + i); !choice.empty()) {
            q.choices.push_back(std::move(choice));
        }
    }
    q.right = s.column_int(10);
    q.clip = {s.column_int(11), s.column_text(12), s.column_text(13), s.column_int(14), s.column_int(15)};
    q.answer_ms = s.column_int(16);
    q.state = db::column_enum<QuizState>(s, 17);
    q.opens_ms = s.column_int(18);
    q.closes_ms = s.column_int(19);
    return q;
}

/// Reads an answer from a row of answer_columns.
QuizAnswer read_answer(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1), s.column_int(2), s.column_int(3)};
}

/// Reads a player.
QuizPlayer read_player(const db::Statement& s) {
    return {s.column_int(0), s.column_text(1), s.column_int(2) != 0};
}

/// Reads the first column as a number.
s64 read_number(const db::Statement& s) {
    return s.column_int(0);
}

/// Refuses a question that a guest cannot answer.
Result<void> check_question(const QuizQuestion& q) {
    if (q.text.empty() || q.choices.size() < 2 || q.choices.size() > max_choices ||
        std::ranges::any_of(q.choices, &std::string::empty)) {
        return fail(ErrorCode::invalid_argument, "A question needs a text and two to four answers.");
    }
    if (q.right < 0 || q.right >= static_cast<s64>(q.choices.size())) {
        return fail(ErrorCode::invalid_argument, "One of the answers must be the right one.");
    }
    if (q.answer_ms <= 0) {
        return fail(ErrorCode::invalid_argument, "The time to answer must be more than 0.");
    }
    for (const std::string& choice : q.choices) {
        if (auto ok = detail::check_text({choice}); !ok) {
            return ok;
        }
    }
    return detail::check_text({q.text, q.clip.title, q.clip.artist});
}

}  // namespace

/// Names the entity.
QuizStore::QuizStore(Opened opened) : OpenVenueStore(std::move(opened), quiz_entity) {}

/// Reads the two tables in one snapshot. Puts the questions in the order of the rounds, which a sort in the database
/// can do only with a join.
Result<QuizPlan> QuizStore::plan(NightId night) {
    const auto snapshot = begin_snapshot();
    if (!snapshot) {
        return snapshot.error();
    }
    auto rounds =
        db::read_rows(*db_, round_columns, "WHERE night_id = ? ORDER BY place_number, id", {night}, read_round);
    if (!rounds) {
        return rounds.error();
    }
    auto questions = db::read_rows(*db_, question_columns, "WHERE night_id = ? ORDER BY round_id, place_number, id",
                                   {night}, read_question_row);
    if (!questions) {
        return questions.error();
    }
    QuizPlan plan{std::move(rounds).value(), std::move(questions).value()};
    std::ranges::stable_sort(plan.questions, {}, [&plan](const QuizQuestion& q) {
        return std::ranges::find(plan.rounds, q.round, &QuizRound::id) - plan.rounds.begin();
    });
    return plan;
}

/// Reads the largest place, because a removed row leaves a hole.
Result<s64> QuizStore::next_position(std::string_view sql, s64 owner) {
    auto rows = db::read_rows(*db_, sql, "", {owner}, read_number);
    if (!rows) {
        return rows.error();
    }
    return rows.value().empty() ? 1 : rows.value().front() + 1;
}

/// The night has a lock, so that two programs do not use the same place.
Result<QuizRoundId> QuizStore::add_round(const QuizRound& round, std::span<const QuizQuestion> questions) {
    if (auto ok = detail::check_text({round.title}); !ok) {
        return ok.error();
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(round.night); !locked) {
        return locked.error();
    }
    const auto position = next_position(
        "SELECT place_number FROM venue_quiz_round WHERE night_id = ? ORDER BY place_number DESC", round.night);
    if (!position) {
        return position.error();
    }
    const auto id = insert_row(
        round.night,
        "INSERT INTO venue_quiz_round (night_id, place_number, title, faster_more, from_zero) VALUES (?, ?, ?, ?, ?)",
        {round.night, position.value(), round.title, s64{round.faster_more}, s64{round.from_zero}});
    if (!id) {
        return id.error();
    }
    s64 place = 0;
    for (QuizQuestion question : questions) {
        question.night = round.night;
        question.round = id.value();
        if (auto added = insert_question(question, ++place); !added) {
            return added.error();
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id.value();
}

/// The place does not change.
Result<void> QuizStore::set_round(const QuizRound& round) {
    if (auto ok = detail::check_text({round.title}); !ok) {
        return ok;
    }
    return change_row(round.night,
                      "UPDATE venue_quiz_round SET title = ?, faster_more = ?, from_zero = ? WHERE id = ? AND "
                      "night_id = ?",
                      {round.title, s64{round.faster_more}, s64{round.from_zero}, round.id, round.night}, no_round);
}

/// Removes the children first, because they have no foreign key to the round.
Result<void> QuizStore::remove_round(NightId night, QuizRoundId round) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked;
    }
    for (const char* sql : {"DELETE FROM venue_quiz_answer WHERE night_id = ? AND question_id IN "
                            "(SELECT id FROM venue_quiz_question WHERE round_id = ?)",
                            "DELETE FROM venue_quiz_question WHERE night_id = ? AND round_id = ?"}) {
        if (auto removed = db_->run(sql, {night, round}); !removed) {
            return removed.error();
        }
    }
    if (auto removed =
            change_row(night, "DELETE FROM venue_quiz_round WHERE night_id = ? AND id = ?", {night, round}, no_round);
        !removed) {
        return removed;
    }
    return batch.value().commit();
}

/// Tests that the round is in the night.
Result<QuizQuestionId> QuizStore::add_question(const QuizQuestion& question) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(question.night); !locked) {
        return locked.error();
    }
    if (auto round = db::read_row(*db_, round_columns, "WHERE id = ? AND night_id = ?",
                                  {question.round, question.night}, read_round, no_round);
        !round) {
        return round.error();
    }
    const auto position = next_position(
        "SELECT place_number FROM venue_quiz_question WHERE round_id = ? ORDER BY place_number DESC", question.round);
    if (!position) {
        return position.error();
    }
    auto id = insert_question(question, position.value());
    if (!id) {
        return id;
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// A new question is always ready.
Result<QuizQuestionId> QuizStore::insert_question(const QuizQuestion& q, s64 position) {
    if (auto ok = check_question(q); !ok) {
        return ok.error();
    }
    std::array<std::string, max_choices> choices;
    std::ranges::copy(q.choices, choices.begin());
    return insert_row(
        q.night,
        "INSERT INTO venue_quiz_question (night_id, round_id, place_number, kind, question_text, "
        "choice_1, choice_2, choice_3, choice_4, right_choice, track_id, song_title, song_artist, "
        "from_ms, to_ms, answer_ms, state, opens_ms, closes_ms) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, 0, 0)",
        {q.night, q.round, position, enum_value(q.kind), q.text, choices[0], choices[1], choices[2], choices[3],
         q.right, q.clip.track, q.clip.title, q.clip.artist, q.clip.from_ms, q.clip.to_ms, q.answer_ms});
}

/// Compares the night too, so that an ID of a different night finds nothing.
Result<QuizQuestion> QuizStore::read_question(NightId night, QuizQuestionId question) {
    return db::read_row(*db_, question_columns, "WHERE id = ? AND night_id = ?", {question, night}, read_question_row,
                        no_question);
}

/// The lock of the night comes before the read, so that the test is correct when two programs change the question.
template <class Change>
Result<void> QuizStore::change_question(NightId night, QuizQuestionId question, Change change) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked;
    }
    auto found = read_question(night, question);
    if (!found) {
        return found.error();
    }
    if (Result<void> changed = change(found.value()); !changed) {
        return changed;
    }
    return batch.value().commit();
}

/// The place, the state and the times do not change.
Result<void> QuizStore::set_question(const QuizQuestion& question) {
    if (auto ok = check_question(question); !ok) {
        return ok;
    }
    return change_question(question.night, question.id, [&](const QuizQuestion& old) -> Result<void> {
        if (old.state != QuizState::ready) {
            return fail(ErrorCode::conflict, "The guests saw this question.");
        }
        std::array<std::string, max_choices> choices;
        std::ranges::copy(question.choices, choices.begin());
        return change_row(question.night,
                          "UPDATE venue_quiz_question SET kind = ?, question_text = ?, choice_1 = ?, choice_2 = ?, "
                          "choice_3 = ?, choice_4 = ?, right_choice = ?, track_id = ?, song_title = ?, "
                          "song_artist = ?, from_ms = ?, to_ms = ?, answer_ms = ? WHERE id = ? AND night_id = ?",
                          {enum_value(question.kind), question.text, choices[0], choices[1], choices[2], choices[3],
                           question.right, question.clip.track, question.clip.title, question.clip.artist,
                           question.clip.from_ms, question.clip.to_ms, question.answer_ms, question.id, question.night},
                          no_question);
    });
}

/// The other columns do not change with the state.
Result<void> QuizStore::write_state(const QuizQuestion& q) {
    return change_row(
        q.night, "UPDATE venue_quiz_question SET state = ?, opens_ms = ?, closes_ms = ? WHERE id = ? AND night_id = ?",
        {enum_value(q.state), q.opens_ms, q.closes_ms, q.id, q.night}, no_question);
}

/// The answers of a question that was shown go away too, so the points change.
Result<void> QuizStore::remove_question(NightId night, QuizQuestionId question) {
    return change_question(night, question, [&](const QuizQuestion& q) -> Result<void> {
        if (q.state == QuizState::asked) {
            return fail(ErrorCode::conflict, "The guests answer this question now.");
        }
        if (auto removed = db_->run("DELETE FROM venue_quiz_answer WHERE question_id = ?", {question}); !removed) {
            return removed.error();
        }
        return change_row(night, "DELETE FROM venue_quiz_question WHERE id = ? AND night_id = ?", {question, night},
                          no_question);
    });
}

/// Looks for a different question under the same lock.
Result<void> QuizStore::ask(NightId night, QuizQuestionId question, s64 opens_ms) {
    return change_question(night, question, [&](QuizQuestion& q) -> Result<void> {
        auto asked = db::read_rows(*db_, "SELECT id FROM venue_quiz_question ", "WHERE night_id = ? AND state = ?",
                                   {night, enum_value(QuizState::asked)}, read_number);
        if (!asked) {
            return asked.error();
        }
        if (!asked.value().empty()) {
            return fail(ErrorCode::conflict, "The guests answer a question now.");
        }
        if (q.state != QuizState::ready) {
            return fail(ErrorCode::conflict, "The question was asked before.");
        }
        q.state = QuizState::asked;
        q.opens_ms = opens_ms;
        q.closes_ms = opens_ms + q.answer_ms;
        return write_state(q);
    });
}

/// A question that closed does not open again, because some guests put their phones away.
Result<void> QuizStore::add_time(NightId night, QuizQuestionId question, s64 by_ms, s64 now_ms) {
    if (by_ms <= 0) {
        return fail(ErrorCode::invalid_argument, "The time must be more than 0.");
    }
    return change_question(night, question, [&](QuizQuestion& q) -> Result<void> {
        if (q.state != QuizState::asked || now_ms >= q.closes_ms) {
            return fail(ErrorCode::conflict, "The time for the question is over.");
        }
        q.closes_ms += by_ms;
        return write_state(q);
    });
}

/// Ends the time now when the host does not wait for all the answers.
Result<void> QuizStore::show_answer(NightId night, QuizQuestionId question, s64 now_ms) {
    return change_question(night, question, [&](QuizQuestion& q) -> Result<void> {
        if (q.state != QuizState::asked) {
            return fail(ErrorCode::conflict, "The question is not asked now.");
        }
        q.state = QuizState::shown;
        q.closes_ms = std::min(q.closes_ms, std::max(now_ms, q.opens_ms));
        return write_state(q);
    });
}

/// The answers stay, but they do not count.
Result<void> QuizStore::skip(NightId night, QuizQuestionId question) {
    return change_question(night, question, [&](QuizQuestion& q) -> Result<void> {
        if (q.state != QuizState::ready && q.state != QuizState::asked) {
            return fail(ErrorCode::conflict, "The question is over.");
        }
        q.state = QuizState::skipped;
        return write_state(q);
    });
}

/// Removes the answers, because each phone can answer one time.
Result<void> QuizStore::ask_again(NightId night, QuizQuestionId question) {
    return change_question(night, question, [&](QuizQuestion& q) -> Result<void> {
        if (q.state == QuizState::asked) {
            return fail(ErrorCode::conflict, "The guests answer this question now.");
        }
        if (auto removed = db_->run("DELETE FROM venue_quiz_answer WHERE question_id = ?", {question}); !removed) {
            return removed.error();
        }
        q.state = QuizState::ready;
        q.opens_ms = 0;
        q.closes_ms = 0;
        return write_state(q);
    });
}

/// Tests the time and the first answer under the lock of the night, so that no answer comes in after the right one
/// shows.
Result<QuizAnswered> QuizStore::answer(NightId night, const QuizAnswer& answer) {
    QuizAnswered result = QuizAnswered::counted;
    auto done = change_question(night, answer.question, [&](const QuizQuestion& q) -> Result<void> {
        if (answer.choice < 0 || answer.choice >= static_cast<s64>(q.choices.size())) {
            return fail(ErrorCode::invalid_argument, "The question does not have this answer.");
        }
        if (q.phase(answer.at_ms) != QuizPhase::open) {
            result = QuizAnswered::closed;
            return {};
        }
        const auto before = answer_of(answer.question, answer.phone);
        if (!before) {
            return before.error();
        }
        if (before.value()) {
            result = QuizAnswered::already;
            return {};
        }
        const auto added = insert_row(
            night,
            "INSERT INTO venue_quiz_answer (night_id, question_id, phone_id, choice, at_ms) VALUES (?, ?, ?, ?, ?)",
            {night, answer.question, answer.phone, answer.choice, answer.at_ms});
        return added ? Result<void>{} : added.error();
    });
    return done ? Result<QuizAnswered>(result) : done.error();
}

/// The pair has an index.
Result<std::optional<QuizAnswer>> QuizStore::answer_of(QuizQuestionId question, PhoneId phone) {
    auto rows =
        db::read_rows(*db_, answer_columns, "WHERE question_id = ? AND phone_id = ?", {question, phone}, read_answer);
    if (!rows) {
        return rows.error();
    }
    return rows.value().empty() ? std::optional<QuizAnswer>{} : rows.value().front();
}

/// The order has no meaning.
Result<std::vector<QuizAnswer>> QuizStore::answers(NightId night) {
    return db::read_rows(*db_, answer_columns, "WHERE night_id = ?", {night}, read_answer);
}

/// A phone that is forgotten is not a player.
Result<std::vector<QuizPlayer>> QuizStore::players(NightId night) {
    return db::read_rows(*db_, "SELECT id, guest_name, is_blocked FROM venue_phone ",
                         "WHERE night_id = ? AND id IN (SELECT phone_id FROM venue_quiz_answer WHERE night_id = ?)",
                         {night, night}, read_player);
}

/// The plan is from a moment before, so an answer to a question that is new does not count yet.
Result<QuizTable> QuizStore::table(NightId night, const QuizPlan& plan) {
    const auto all = answers(night);
    if (!all) {
        return all.error();
    }
    const auto who = players(night);
    if (!who) {
        return who.error();
    }
    return quiz_table(plan, all.value(), who.value());
}

}  // namespace dc::venue
